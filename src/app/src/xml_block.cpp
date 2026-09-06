#include "xml_block.hpp"

#include <optional>

namespace th::app {

XmlBlock readXmlBlock(const container::Pack& pack, u32 item)
{
    XmlBlock block;
    block.item = item;
    const container::Entry* entry = pack.topList().find(item);
    if (entry == nullptr) {
        return block;
    }
    block.present = true;
    const std::optional<container::List> list = container::parseList(pack.bytes(), *entry);
    if (!list || list->size() != 3 || list->entries[0].id != 10 || list->entries[1].id != 11 ||
        list->entries[2].id != 12) {
        return block; // an empty template: present, nothing else to show
    }
    block.path = container::readLengthString(pack.bytes(), list->entries[0]);
    block.declaredSize = container::readI32(pack.bytes(), list->entries[1]);
    const container::Entry& text = list->entries[2];
    block.text.assign(reinterpret_cast<const char*>(pack.bytes().data()) + text.offset(), text.size());
    return block;
}

} // namespace th::app
