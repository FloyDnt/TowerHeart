#include <th/lab/diff.hpp>

#include <algorithm>
#include <map>
#include <optional>

namespace th::lab {

namespace {

ByteSpan slice(ByteSpan file, Span span)
{
    const u64 end = std::min<u64>(span.end, file.size());
    const u64 begin = std::min<u64>(span.offset, end);
    return file.subspan(static_cast<size_t>(begin), static_cast<size_t>(end - begin));
}

} // namespace

const char* diffStateName(DiffState state)
{
    switch (state) {
    case DiffState::OnlyA: return "only A";
    case DiffState::OnlyB: return "only B";
    case DiffState::Same: return "same";
    case DiffState::Different: return "differs";
    }
    return "?";
}

Result<RecordDiff> recordDiff(const RecordView& a, const RecordView& b)
{
    std::optional<container::Record> recordA = container::parseRecord(a.file, a.span);
    std::optional<container::Record> recordB = container::parseRecord(b.file, b.span);
    if (!recordA) {
        return Error("not a record: " + a.label);
    }
    if (!recordB) {
        return Error("not a record: " + b.label);
    }

    RecordDiff diff;
    diff.labelA = a.label;
    diff.labelB = b.label;
    diff.flagA = recordA->flagText();
    diff.flagB = recordB->flagText();
    diff.flagsDiffer = recordA->flag != recordB->flag;

    std::map<u32, const container::Entry*> left;
    std::map<u32, const container::Entry*> right;
    for (const container::Entry& entry : recordA->list.entries) {
        left.emplace(entry.id, &entry);
    }
    for (const container::Entry& entry : recordB->list.entries) {
        right.emplace(entry.id, &entry);
    }

    std::map<u32, int> ids;
    for (const auto& [id, entry] : left) {
        ids[id] |= 1;
    }
    for (const auto& [id, entry] : right) {
        ids[id] |= 2;
    }

    for (const auto& [id, sides] : ids) {
        FieldDiff field;
        field.id = id;
        if (sides == 1) {
            field.state = DiffState::OnlyA;
            field.sizeA = left[id]->size();
            ++diff.onlyA;
        } else if (sides == 2) {
            field.state = DiffState::OnlyB;
            field.sizeB = right[id]->size();
            ++diff.onlyB;
        } else {
            const ByteSpan bytesA = slice(a.file, left[id]->data);
            const ByteSpan bytesB = slice(b.file, right[id]->data);
            field.sizeA = bytesA.size();
            field.sizeB = bytesB.size();
            field.sizeDiffers = bytesA.size() != bytesB.size();
            const size_t shared = std::min(bytesA.size(), bytesB.size());
            size_t at = 0;
            while (at < shared && bytesA[at] == bytesB[at]) {
                ++at;
            }
            if (at == shared && !field.sizeDiffers) {
                field.state = DiffState::Same;
                ++diff.same;
            } else {
                field.state = DiffState::Different;
                field.firstDifference = at;
                ++diff.different;
            }
        }
        diff.fields.push_back(field);
    }
    return diff;
}

} // namespace th::lab
