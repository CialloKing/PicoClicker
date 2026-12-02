#include "pe.h"

#include <algorithm>

namespace pico
{
Pe::Pe(ByteView input) : image(input)
{
    require(u16(image, 0) == 0x5a4d, "Expected an MZ image");
    pe = u32(image, 60);
    require(u32(image, pe) == 0x4550, "Expected a PE signature");
    optional = pe + coffSize;
    optionalSize = u16(image, pe + 20);
    table = optional + optionalSize;
    machine = u16(image, pe + 4);
    const auto magic = u16(image, optional);
    require(magic == 0x10b || magic == 0x20b, "Expected a PE32 or PE32+ optional header");
    plus = magic == 0x20b;
    directories = optional + (plus ? 112 : 96);
    require(directories <= table && table <= image.size(), "Invalid PE optional header size");
    directoryCount = u32(image, directories - 4);
    require(directoryCount <= (table - directories) / 8, "PE data directories exceed the optional header");
    headers = u32(image, optional + 60);
    const auto sectionCount = u16(image, pe + 6);
    require(headers <= image.size() && contains(headers, table, sectionCount * sectionHeaderSize),
        "PE section table exceeds the image headers");
    for (Offset index = 0; index < sectionCount; ++index)
    {
        const auto field = table + index * sectionHeaderSize;
        const auto nameSize = stringEnd(image, field, field + 8) - field;
        Section section
        {
            std::string(reinterpret_cast<const char*>(image.data() + field), static_cast<std::size_t>(nameSize)),
            field, u32(image, field + 8), u32(image, field + 12), u32(image, field + 16),
            u32(image, field + 20), u32(image, field + 36)
        };
        require(contains(image.size(), section.offset, section.rawSize), "PE section exceeds the image");
        sections.push_back(std::move(section));
    }
}

Offset Pe::directoryField(DirectoryIndex index) const
{
    return directories + 8 * static_cast<Offset>(index);
}

Directory Pe::directory(DirectoryIndex index) const
{
    if (static_cast<Offset>(index) >= directoryCount)
    {
        return {0, 0};
    }
    const auto field = directoryField(index);
    return {u32(image, field), u32(image, field + 4)};
}

Offset Pe::imageBase() const
{
    return pointer(optional + (plus ? 24 : 28));
}

Offset Pe::pointer(Offset offset) const
{
    if (plus)
    {
        return u64(image, offset);
    }
    return u32(image, offset);
}

Offset MappedBytes::read(Offset offset, Offset width) const
{
    require(width <= 8 && contains(size, offset, width), "PE read exceeds the mapped image");
    if (contains(file.size(), offset, width))
    {
        if (width == 8)
        {
            return u64(file, offset);
        }
        if (width == 4)
        {
            return u32(file, offset);
        }
    }
    // A thunk or descriptor can end in loader-supplied zeros past the disk bytes.
    Offset value = 0;
    for (Offset index = 0; index < width && offset + index < file.size(); ++index)
    {
        value |= static_cast<Offset>(file[static_cast<std::size_t>(offset + index)]) << (8 * index);
    }
    return value;
}

MappedBytes Pe::mappedBytes(Offset rva) const
{
    const auto alignment = u32(image, optional + 32);
    const auto headerExtent = alignment != 0 ? alignUp(headers, alignment) : headers;
    if (rva < headerExtent)
    {
        const auto file = rva < headers ? slice(image, rva, headers - rva) : ByteView{};
        return {file, headerExtent - rva};
    }
    for (const auto& section : sections)
    {
        const auto extent = (std::max)(section.rawSize, section.size);
        if (rva >= section.rva && rva - section.rva < extent)
        {
            const auto displacement = rva - section.rva;
            const auto file = displacement < section.rawSize ?
                slice(image, section.offset + displacement, section.rawSize - displacement) : ByteView{};
            return {file, extent - displacement};
        }
    }
    return {};
}

ByteView Pe::rvaBytes(Offset rva) const
{
    return mappedBytes(rva).file;
}

std::vector<RelocationBlock> relocationBlocks(ByteView image, Offset start, Offset size)
{
    std::vector<RelocationBlock> blocks;
    if (!contains(image.size(), start, size))
    {
        return {};
    }
    const auto end = start + size;
    for (auto offset = start; offset < end;)
    {
        if (!contains(end, offset, 8))
        {
            return {};
        }
        const auto length = u32(image, offset + 4);
        if (length < 8 || length % 4 || !contains(end, offset, length))
        {
            return {};
        }
        blocks.push_back({u32(image, offset), offset + 8, offset + length});
        offset += length;
    }
    return blocks;
}

bool dropEmptyDirectory(ByteView image, Offset& table, Offset& count)
{
    if (count <= 13 || u64(image, table - 8) != 0)
    {
        return false;
    }
    table -= 8;
    --count;
    return true;
}
}
