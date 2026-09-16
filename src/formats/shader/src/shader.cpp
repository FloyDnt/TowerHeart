#include <th/shader/shader.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace th::shader {

namespace {

using container::Entry;
using container::List;

u32 bigEndianU32(ByteSpan bytes, size_t at)
{
    return (static_cast<u32>(bytes[at]) << 24) | (static_cast<u32>(bytes[at + 1]) << 16) |
           (static_cast<u32>(bytes[at + 2]) << 8) | static_cast<u32>(bytes[at + 3]);
}

Result<i32> sizeField(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    if (entry == nullptr || entry->size() != 4) {
        return Error("field " + std::to_string(id) + " is not a four byte size");
    }
    return container::readI32(file, *entry);
}

Result<std::string> stringField(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    if (entry == nullptr || entry->size() < 4) {
        return Error("field " + std::to_string(id) + " is not a string");
    }
    return container::readLengthString(file, *entry);
}

Bytes blobOf(ByteSpan file, const Entry& entry)
{
    const ByteSpan view = file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    return Bytes(view.begin(), view.end());
}

bool sameCaseless(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

bool ConsoleHeader::consistent(Stage stage, u64 blobSize) const
{
    const u32 expected = stage == Stage::Vertex ? kVertexMagic : kPixelMagic;
    return magic == expected && reserved == 0 && static_cast<u64>(firstPart) + secondPart == blobSize &&
           blobSize >= kSize;
}

Result<Program> parseProgram(ByteSpan file, const container::AssetRecord& record)
{
    if (!recordClass::isProgram(record.record.flag)) {
        return Error(record.chunk + " is not a shader program record");
    }
    try {
        Program program;
        program.chunk = record.chunk;
        program.name = record.name;
        program.stage = record.record.flag == recordClass::kVertexShader ? Stage::Vertex : Stage::Pixel;
        const List& fields = record.record.list;

        Result<i32> codeSize = sizeField(file, fields, programField::kByteCodeSize);
        Result<i32> consoleSize = sizeField(file, fields, programField::kConsoleSize);
        Result<std::string> source = stringField(file, fields, programField::kSourcePath);
        Result<std::string> secondSource = stringField(file, fields, programField::kSecondSourcePath);
        for (const Status status : {codeSize ? Status::success() : Status(codeSize.error()),
                                    consoleSize ? Status::success() : Status(consoleSize.error()),
                                    source ? Status::success() : Status(source.error()),
                                    secondSource ? Status::success() : Status(secondSource.error())}) {
            if (!status) {
                return Error(record.chunk + ": " + status.error().message);
            }
        }
        program.sourcePath = *source;
        program.secondSourcePath = *secondSource;

        const Entry* payload = fields.find(programField::kPayload);
        if (payload == nullptr) {
            return Error(record.chunk + ": no payload list in field 1");
        }
        const std::optional<List> list = container::parseList(file, *payload);
        if (!list) {
            return Error(record.chunk + ": field 1 is not a list");
        }
        const Entry* code = list->find(programField::kPayloadByteCode);
        const Entry* console = list->find(programField::kPayloadConsole);
        Result<i32> payloadCodeSize = sizeField(file, *list, programField::kPayloadByteCodeSize);
        Result<i32> payloadConsoleSize = sizeField(file, *list, programField::kPayloadConsoleSize);
        if (code == nullptr || console == nullptr || !payloadCodeSize || !payloadConsoleSize) {
            return Error(record.chunk + ": the payload list is not {60 size, 61 byte code, 65 size, 66 console}");
        }
        // the record states the size of each blob twice; a disagreement would
        // mean the layout is not the one this reader knows
        if (*codeSize != *payloadCodeSize || static_cast<u64>(*codeSize) != code->size()) {
            return Error(record.chunk + ": byte code size " + std::to_string(*codeSize) +
                         " disagrees with the blob of " + std::to_string(code->size()) + " bytes");
        }
        if (*consoleSize != *payloadConsoleSize || static_cast<u64>(*consoleSize) != console->size()) {
            return Error(record.chunk + ": console build size " + std::to_string(*consoleSize) +
                         " disagrees with the blob of " + std::to_string(console->size()) + " bytes");
        }
        program.byteCode = blobOf(file, *code);
        program.consoleBuild = blobOf(file, *console);

        Result<ByteCode> parsed = parseByteCode(ByteSpan(program.byteCode));
        if (!parsed) {
            return Error(record.chunk + ": " + parsed.error().message);
        }
        if (parsed->stage != program.stage) {
            return Error(record.chunk + ": the record class says " + stageName(program.stage) +
                         " but the byte code is a " + stageName(parsed->stage) + " program");
        }
        program.code = std::move(*parsed);

        if (program.consoleBuild.size() >= ConsoleHeader::kSize) {
            const ByteSpan head(program.consoleBuild);
            program.console.magic = bigEndianU32(head, 0);
            program.console.firstPart = bigEndianU32(head, 4);
            program.console.secondPart = bigEndianU32(head, 8);
            program.console.reserved = bigEndianU32(head, 12);
        }
        return program;
    } catch (const ReadError& error) {
        return Error(record.chunk + ": " + error.what());
    }
}

Result<Include> parseInclude(ByteSpan file, const container::AssetRecord& record)
{
    if (!recordClass::isInclude(record.record.flag)) {
        return Error(record.chunk + " is not a shader include record");
    }
    try {
        Include include;
        include.chunk = record.chunk;
        include.name = record.name;
        Result<std::string> text = stringField(file, record.record.list, includeField::kText);
        if (!text) {
            return Error(record.chunk + ": " + text.error().message);
        }
        include.text = std::move(*text);
        // the stored length counts a terminating zero on some records
        while (!include.text.empty() && include.text.back() == '\0') {
            include.text.pop_back();
        }
        return include;
    } catch (const ReadError& error) {
        return Error(record.chunk + ": " + error.what());
    }
}

ShaderLoader::ShaderLoader(const container::Pack& pack) : m_pack(pack)
{
    for (container::AssetRecord& record : pack.assetRecords()) {
        if (recordClass::isShaderResource(record.record.flag)) {
            m_records.push_back(std::move(record));
        }
    }
}

std::vector<const container::AssetRecord*> ShaderLoader::programs() const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (recordClass::isProgram(record.record.flag)) {
            out.push_back(&record);
        }
    }
    return out;
}

std::vector<const container::AssetRecord*> ShaderLoader::includes() const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (recordClass::isInclude(record.record.flag)) {
            out.push_back(&record);
        }
    }
    return out;
}

Result<Program> ShaderLoader::loadProgram(const container::AssetRecord& record) const
{
    return parseProgram(m_pack.bytes(), record);
}

Result<Include> ShaderLoader::loadInclude(const container::AssetRecord& record) const
{
    return parseInclude(m_pack.bytes(), record);
}

std::vector<const container::AssetRecord*> ShaderLoader::find(std::string_view chunkOrName) const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (sameCaseless(record.chunk, chunkOrName) || sameCaseless(record.name, chunkOrName)) {
            out.push_back(&record);
        }
    }
    return out;
}

} // namespace th::shader
