#include <th/lab/values.hpp>

#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace th::lab {

namespace {

/// The same bound the structure tree and the class survey use, so one float
/// is not called plausible in one place and doubtful in another.
bool plausibleFloat(double value)
{
    if (std::isnan(value) || std::isinf(value)) {
        return false;
    }
    const double magnitude = std::fabs(value);
    return magnitude == 0.0 || (magnitude > 1e-6 && magnitude < 1e7);
}

template <typename T>
T readAs(ByteSpan bytes, u64 offset)
{
    T value{};
    std::memcpy(&value, bytes.data() + static_cast<size_t>(offset), sizeof(T));
    return value;
}

/// Floats are shown with the digits their type actually carries: more would
/// print the rounding of the binary value, fewer would hide a difference.
std::string floatText(double value, int digits)
{
    std::ostringstream out;
    out << std::setprecision(digits) << value;
    return out.str();
}

std::string hexByte(u8 value)
{
    std::ostringstream out;
    out << "0x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(value);
    return out.str();
}

bool printableByte(u8 byte)
{
    return byte == '\t' || byte == '\r' || byte == '\n' || (byte >= 0x20 && byte < 0x7f);
}

/// The string reading, when an int32 length followed by that many characters
/// fits in what is left. Plausibility is decided on the first characters
/// only: a length of a megabyte is garbage whatever stands behind it.
void addString(ByteSpan bytes, u64 offset, u64 available, std::vector<Reading>& out)
{
    if (available < 4) {
        return;
    }
    const i32 length = readAs<i32>(bytes, offset);
    if (length < 0 || static_cast<u64>(length) > kMaxStringLength || 4 + static_cast<u64>(length) > available) {
        return;
    }
    const auto count = static_cast<size_t>(length);
    const u8* text = bytes.data() + static_cast<size_t>(offset) + 4;
    size_t trimmed = count;
    while (trimmed > 0 && text[trimmed - 1] == 0) {
        --trimmed; // the counted bytes may carry a terminator the text does not
    }
    bool printable = trimmed > 0;
    for (size_t i = 0; i < trimmed && printable; ++i) {
        printable = printableByte(text[i]);
    }

    std::string shown;
    for (size_t i = 0; i < trimmed && i < kShownStringLength; ++i) {
        shown += printableByte(text[i]) ? static_cast<char>(text[i]) : '.';
    }
    if (trimmed > kShownStringLength) {
        shown += "...";
    }
    Reading reading;
    reading.kind = ValueKind::String;
    reading.size = 4 + static_cast<u64>(length);
    reading.text = "\"" + shown + "\" (" + std::to_string(length) + ")";
    reading.plausible = printable;
    out.push_back(std::move(reading));
}

void addQuaternion(ByteSpan bytes, u64 offset, u64 available, std::vector<Reading>& out)
{
    if (available < 16) {
        return;
    }
    f32 parts[4];
    std::memcpy(parts, bytes.data() + static_cast<size_t>(offset), sizeof(parts));
    double square = 0.0;
    bool finite = true;
    std::string text;
    for (int i = 0; i < 4; ++i) {
        finite = finite && !std::isnan(parts[i]) && !std::isinf(parts[i]);
        square += static_cast<double>(parts[i]) * static_cast<double>(parts[i]);
        text += (i ? ", " : "") + floatText(parts[i], 7);
    }
    Reading reading;
    reading.kind = ValueKind::Quaternion;
    reading.size = 16;
    reading.text = std::move(text);
    // a rotation is stored normalised, so the length is what tells four
    // floats that happen to sit here apart from an actual quaternion
    reading.plausible = finite && std::fabs(std::sqrt(square) - 1.0) < 0.01;
    out.push_back(std::move(reading));
}

void addColor(ByteSpan bytes, u64 offset, u64 available, std::vector<Reading>& out)
{
    if (available < 4) {
        return;
    }
    const u8* rgba = bytes.data() + static_cast<size_t>(offset);
    std::ostringstream text;
    text << "#" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(rgba[0]) << std::setw(2)
         << static_cast<unsigned>(rgba[1]) << std::setw(2) << static_cast<unsigned>(rgba[2]);
    Reading reading;
    reading.kind = ValueKind::Color;
    reading.size = 4;
    reading.text = text.str() + ", a=" + std::to_string(static_cast<unsigned>(rgba[3]));
    out.push_back(std::move(reading));
}

} // namespace

const char* valueKindName(ValueKind kind)
{
    switch (kind) {
    case ValueKind::I8: return "i8";
    case ValueKind::U8: return "u8";
    case ValueKind::I16: return "i16";
    case ValueKind::U16: return "u16";
    case ValueKind::I32: return "i32";
    case ValueKind::U32: return "u32";
    case ValueKind::F32: return "f32";
    case ValueKind::F64: return "f64";
    case ValueKind::String: return "string";
    case ValueKind::Quaternion: return "quaternion";
    case ValueKind::Color: return "color";
    }
    return "?";
}

const Reading* CursorValues::of(ValueKind kind) const
{
    for (const Reading& reading : readings) {
        if (reading.kind == kind) {
            return &reading;
        }
    }
    return nullptr;
}

CursorValues interpretAt(ByteSpan bytes, u64 offset)
{
    CursorValues values;
    values.offset = offset;
    if (offset >= bytes.size()) {
        return values;
    }
    values.available = bytes.size() - offset;

    const u8 byte = bytes[static_cast<size_t>(offset)];
    values.readings.push_back({ValueKind::I8, 1, std::to_string(static_cast<int>(static_cast<i8>(byte))), true});
    values.readings.push_back(
        {ValueKind::U8, 1, std::to_string(static_cast<unsigned>(byte)) + " (" + hexByte(byte) + ")", true});
    if (values.available >= 2) {
        values.readings.push_back({ValueKind::I16, 2, std::to_string(readAs<i16>(bytes, offset)), true});
        values.readings.push_back({ValueKind::U16, 2, std::to_string(readAs<u16>(bytes, offset)), true});
    }
    if (values.available >= 4) {
        values.readings.push_back({ValueKind::I32, 4, std::to_string(readAs<i32>(bytes, offset)), true});
        values.readings.push_back({ValueKind::U32, 4, std::to_string(readAs<u32>(bytes, offset)), true});
        const f32 single = readAs<f32>(bytes, offset);
        values.readings.push_back({ValueKind::F32, 4, floatText(single, 7), plausibleFloat(single)});
    }
    if (values.available >= 8) {
        const f64 wide = readAs<f64>(bytes, offset);
        values.readings.push_back({ValueKind::F64, 8, floatText(wide, 15), plausibleFloat(wide)});
    }
    addString(bytes, offset, values.available, values.readings);
    addQuaternion(bytes, offset, values.available, values.readings);
    addColor(bytes, offset, values.available, values.readings);
    return values;
}

} // namespace th::lab
