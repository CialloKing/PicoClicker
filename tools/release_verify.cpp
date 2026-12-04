#include "release.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <sstream>

namespace pico
{
namespace
{
std::string_view readName(ByteView data, Offset hint = 0)
{
    require(hint < data.size(), "Invalid PE import name RVA");
    const auto end = stringEnd(data, hint, data.size());
    require(end > hint && end < data.size(), "Missing PE import name or terminator");
    return {reinterpret_cast<const char*>(data.data() + hint), static_cast<std::size_t>(end - hint)};
}

struct ImportTable
{
    std::vector<std::string> libraries;
    std::vector<std::string_view> symbols;
    bool shared = true;
    bool boundedIat = true;

    bool has(std::string_view symbol) const
    {
        return std::ranges::find(symbols, symbol) != symbols.end();
    }
};

ImportTable readImports(const Pe& pe)
{
    const auto directory = pe.directory(imports);
    const auto addressTable = pe.directory(iat);
    const auto descriptors = pe.mappedBytes(directory.rva);
    require(directory.rva && directory.size <= descriptors.size, "Invalid PE import directory");
    ImportTable table;
    for (Offset descriptor = 0; contains(directory.size, descriptor, descriptorSize); descriptor += descriptorSize)
    {
        const auto address = descriptors.read(descriptor + 16, 4);
        const auto library = descriptors.read(descriptor + 12, 4);
        if (address == 0 && library == 0 && descriptors.read(descriptor, 8) == 0 &&
            descriptors.read(descriptor + 8, 4) == 0)
        {
            return table;
        }
        const auto lookup = descriptors.read(descriptor, 4);
        require(library && address, "Invalid PE import descriptor");
        auto& name = table.libraries.emplace_back(readName(pe.rvaBytes(library)));
        for (auto& character : name)
        {
            if (character >= 'A' && character <= 'Z')
            {
                character = static_cast<char>(character + ('a' - 'A'));
            }
        }
        table.shared &= lookup == 0;
        const auto slots = pe.mappedBytes(lookup != 0 ? lookup : address);
        const auto width = pe.pointerSize();
        Offset slot = 0;
        for (; contains(slots.size, slot, width); slot += width)
        {
            const auto entry = slots.read(slot, width);
            if (entry == 0)
            {
                break;
            }
            if ((entry >> (width * 8 - 1)) == 0)
            {
                table.symbols.push_back(readName(pe.rvaBytes(entry), 2));
            }
        }
        require(contains(slots.size, slot, width) &&
            contains(pe.mappedBytes(address).size, 0, slot + width), "Invalid PE import address table or terminator");
        table.boundedIat &= addressTable.rva != 0 && address >= addressTable.rva &&
            address + slot + width <= addressTable.end();
    }
    require(false, "Missing PE import descriptor terminator");
    return {};
}

ByteView findResource(const Pe& pe, ByteView tree, Offset node, unsigned depth)
{
    const auto count = u16(tree, node + 12) + u16(tree, node + 14);
    slice(tree, node, 16 + 8 * count);
    for (int index = 0; index < count; ++index)
    {
        const auto child = u32(tree, node + 20 + 8 * index);
        if (depth != 0)
        {
            require((child >> 31) != 0, "Invalid PE resource directory level");
            const auto payload = findResource(pe, tree, child & 0x7fffffff, depth - 1);
            if (!payload.empty())
            {
                return payload;
            }
        }
        else
        {
            require((child >> 31) == 0, "Invalid PE resource data entry");
            const auto rva = u32(tree, child);
            const auto size = u32(tree, child + 4);
            require(rva && size, "Empty PE resource payload");
            return slice(pe.rvaBytes(rva), 0, size);
        }
    }
    return {};
}

ByteView findResourceType(const Pe& pe, std::uint32_t type)
{
    const auto directory = pe.directory(resources);
    if (directory.rva == 0 && directory.size == 0)
    {
        return {};
    }
    require(directory.rva && directory.size >= 16, "Invalid PE resource directory");
    const auto tree = slice(pe.rvaBytes(directory.rva), 0, directory.size);
    const auto count = u16(tree, 12) + u16(tree, 14);
    slice(tree, 0, 16 + 8 * count);
    for (int index = 0; index < count; ++index)
    {
        const Offset entry = 16 + 8 * index;
        if (u32(tree, entry) == type)
        {
            const auto child = u32(tree, entry + 4);
            require((child >> 31) != 0, "Invalid PE resource type entry");
            return findResource(pe, tree, child & 0x7fffffff, 1);
        }
    }
    return {};
}

void verifyMap(const fs::path& imagePath, bool experimental)
{
    auto map = imagePath;
    map.replace_extension(".map");
    const auto bytes = readFile(map);
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    bool zeroIat = false;
    bool zeroLongjmp = false;
    for (std::string line; std::getline(input, line);)
    {
        std::istringstream fields(line);
        std::string section, symbol, value, origin;
        if (!(fields >> section >> symbol >> value >> origin))
        {
            continue;
        }
        // Only the short CFG prefix is present. Tail guard slots would use missing fields.
        const auto start = symbol.find_first_not_of('_');
        if (start == std::string::npos || start < 2)
        {
            continue;
        }
        const auto slot = std::string_view(symbol).substr(start);
        require(slot != "guard_memcpy_fptr" && slot != "castguard_check_failure_os_handled_fptr" &&
            !(slot.starts_with("guard_xfg_") && slot.ends_with("_fptr")),
            "Linked guard slot outside the compact load config in " + utf8(map));
        const bool absoluteZero = section == "0000:00000000" && value.find_first_not_of('0') == std::string::npos &&
            origin == "<absolute>";
        zeroIat |= absoluteZero && slot == "guard_iat_count";
        zeroLongjmp |= absoluteZero && slot == "guard_longjmp_count";
    }
    require(!experimental || (zeroIat && zeroLongjmp), "Missing zero guard counts in " + utf8(map));
}

void verifyModern(const Pe& pe, const fs::path& mapImage, Edition edition, bool lld, const ImportTable& table)
{
    const bool experimental = edition == Edition::experimental;
    const bool compactLite = edition == Edition::lite && lld;
    require((!experimental && !compactLite) || (table.shared && table.boundedIat),
        "Expected shared imports within the IAT directory");
    const auto directory = pe.directory(loadConfig);
    const auto config = slice(pe.rvaBytes(directory.rva), 0, directory.size);
    const Offset cookieOffset = pe.plus ? offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, SecurityCookie) :
        offsetof(IMAGE_LOAD_CONFIG_DIRECTORY32, SecurityCookie);
    const Offset flagsOffset = pe.plus ? offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, GuardFlags) :
        offsetof(IMAGE_LOAD_CONFIG_DIRECTORY32, GuardFlags);
    const auto cookie = pe.plus ? u64(config, cookieOffset) : u32(config, cookieOffset);
    const auto flags = u32(config, flagsOffset);
    constexpr auto dllFlags = IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | IMAGE_DLLCHARACTERISTICS_NX_COMPAT |
        IMAGE_DLLCHARACTERISTICS_GUARD_CF;
    constexpr auto guardFlags = IMAGE_GUARD_CF_INSTRUMENTED | IMAGE_GUARD_CF_FUNCTION_TABLE_PRESENT;
    require(directory.rva && cookie && (u16(pe.image, pe.optional + 70) & dllFlags) == dllFlags &&
        (flags & guardFlags) == guardFlags, "Missing PE protection fields");
    const auto unwind = pe.directory(exceptions);
    require(!pe.plus || (unwind.rva && unwind.size >= 12 && unwind.size % 12 == 0 &&
        unwind.size <= pe.rvaBytes(unwind.rva).size()), "x64 unwind data is missing");
    if (experimental || compactLite)
    {
        const auto addressTable = pe.directory(iat).rva;
        require(addressTable >= pe.pointerSize() && cookie == pe.imageBase() + (addressTable - pe.pointerSize()),
            "Expected the stack cookie immediately before the IAT");
    }
    if (experimental || (pe.plus && directory.size == 0xc0))
    {
        constexpr auto tailFlags = 0x03c00000;
        require(!(flags & tailFlags), "Guard flags require the full load config");
        require(!experimental || (directory.size == (pe.plus ? 0x98u : 0x5cu) && !(flags & 0x10000)),
            "Inconsistent experimental load config size or guard flags");
        if (!mapImage.empty())
        {
            verifyMap(mapImage, experimental);
        }
    }
    if (experimental)
    {
        const auto resource = pe.directory(resources);
        require(resource.rva == 0 && resource.size == 0 && table.has("CreateDialogIndirectParamA") &&
            !table.has("GetDlgItemInt"), "Unexpected experimental imports or resource directory");
    }
    else
    {
        require(!findResourceType(pe, 5).empty() && !findResourceType(pe, 24).empty(),
            "Missing dialog or manifest resource");
    }
}

void verifyXp(const Pe& pe, Edition edition, const ImportTable& table)
{
    require(u16(pe.image, pe.optional + 48) == 5 && u16(pe.image, pe.optional + 50) == 1 &&
        u16(pe.image, pe.optional + 68) == IMAGE_SUBSYSTEM_WINDOWS_GUI &&
        !table.has("CreateWaitableTimerExW") && !table.has("SetProcessDpiAwarenessContext"),
        "Unexpected Windows XP subsystem or imports");
    if (edition == Edition::xpLegacy)
    {
        constexpr auto protections = IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | IMAGE_DLLCHARACTERISTICS_NX_COMPAT;
        require((u16(pe.image, pe.optional + 70) & protections) == protections &&
            std::ranges::none_of(pe.sections, [](const Section& section)
            {
                return (section.flags & IMAGE_SCN_MEM_EXECUTE) && (section.flags & IMAGE_SCN_MEM_WRITE);
            }), "Unexpected XP Legacy page protections");
        const auto resource = pe.directory(resources);
        require(table.has("SetTimer") && table.has("GetDlgItemInt") && table.has("DialogBoxIndirectParamA") &&
            table.has("KillTimer") && table.has("EndDialog") && !table.has("CreateWaitableTimerW") &&
            !table.has("SetWaitableTimer") && !table.has("CancelWaitableTimer") &&
            !table.has("MsgWaitForMultipleObjectsEx") && !table.has("PeekMessageA") &&
            table.shared && table.boundedIat && resource.rva == 0 && resource.size == 0 &&
            pe.directory(loadConfig).rva == 0 && pe.directory(loadConfig).size == 0,
            "Unexpected XP Legacy imports, resources or load config");
    }
    else
    {
        constexpr std::string_view font("M\0S\0 \0S\0h\0e\0l\0l\0 \0D\0l\0g\0", 24);
        const auto dialog = findResourceType(pe, 5);
        require(table.has("CreateWaitableTimerW") && !findResourceType(pe, 24).empty() &&
            !std::ranges::search(dialog, font).empty(), "Unexpected XP Lite imports or dialog resources");
    }
}

void verifyLayout(const Pe& pe)
{
    const auto alignment = u32(pe.image, pe.optional + 32);
    const auto diskAlignment = u32(pe.image, pe.optional + 36);
    const auto size = u32(pe.image, pe.optional + 56);
    const auto entry = u32(pe.image, pe.optional + 16);
    require(alignment && diskAlignment && size % alignment == 0 && pe.headers % diskAlignment == 0,
        "Invalid PE alignment");
    auto virtualEnd = alignUp(pe.headers, alignment);
    bool executableEntry = false;
    std::vector<std::pair<Offset, Offset>> rawRanges;
    for (const auto& section : pe.sections)
    {
        const auto mappedSize = (std::max)(section.size, section.rawSize);
        require(section.rva % alignment == 0 && section.rva >= virtualEnd &&
            contains(size, section.rva, mappedSize), "Overlapping or out-of-bounds PE virtual sections");
        virtualEnd = alignUp(section.rva + mappedSize, alignment);
        if (section.rawSize)
        {
            require(section.offset >= pe.headers && section.offset % diskAlignment == 0,
                "Invalid PE section file offset");
            rawRanges.emplace_back(section.offset, section.rawEnd());
        }
        executableEntry |= (section.flags & IMAGE_SCN_MEM_EXECUTE) && entry >= section.rva &&
            entry - section.rva < section.rawSize;
    }
    require(executableEntry, "PE entry point is outside the executable file data");
    std::ranges::sort(rawRanges);
    auto rawEnd = pe.headers;
    for (const auto& [start, end] : rawRanges)
    {
        require(start >= rawEnd, "Overlapping PE sections on disk");
        rawEnd = end;
    }
}

void verifyRelocations(const Pe& pe)
{
    const auto directory = pe.directory(relocations);
    const auto raw = pe.rvaBytes(directory.rva);
    const auto blocks = relocationBlocks(raw, 0, directory.size);
    require(directory.rva && !blocks.empty(), "Missing or malformed PE base relocations");
    for (const auto& block : blocks)
    {
        require(block.page % pageAlignment == 0, "Unaligned PE relocation page");
        for (auto entry = block.entries; entry < block.end; entry += 2)
        {
            const auto fixup = u16(raw, entry);
            const auto type = fixup >> 12;
            if (type != IMAGE_REL_BASED_ABSOLUTE)
            {
                const auto address = block.page + (fixup & 0xfff);
                require(type == (pe.plus ? IMAGE_REL_BASED_DIR64 : IMAGE_REL_BASED_HIGHLOW) &&
                    pe.mappedBytes(address).size >= pe.pointerSize(),
                    "PE relocation references unmapped data or uses the wrong type");
            }
        }
    }
}
}

void verifyReleaseImage(const Pe& pe, Edition edition, bool x64, bool lld, const fs::path& mapImage)
{
    require(pe.plus == x64 && pe.machine == (x64 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386),
        "Unexpected PE architecture");
    verifyLayout(pe);
    verifyRelocations(pe);
    auto table = readImports(pe);
    if (edition == Edition::xpLegacy || edition == Edition::experimental)
    {
        for (auto& library : table.libraries)
        {
            if (library == "kernel32" || library == "user32")
            {
                library += ".dll";
            }
        }
    }
    std::ranges::sort(table.libraries);
    require(table.libraries == std::vector<std::string>{"kernel32.dll", "user32.dll"}, "Unexpected PE DLL imports");
    if (edition == Edition::xpLite || edition == Edition::xpLegacy)
    {
        verifyXp(pe, edition, table);
    }
    else
    {
        verifyModern(pe, mapImage, edition, lld, table);
    }
}
}

namespace pico
{
void verifyXpExtreme(ByteView image)
{
    // Crinkler TINYHEADER overlaps code and headers, has no section table and
    // deliberately truncates SizeOfOptionalHeader. Do not construct Pe here.
    require(image.size() >= 0x80 && image.size() <= 1023, "XP Extreme size must be 128..1023 bytes");
    require(u16(image, 0) == 0x5a4d && u32(image, 0x3c) == 4 && u32(image, 4) == 0x4550,
        "Invalid Crinkler tiny PE signature or offset");
    require(u16(image, 8) == 0x14c && u16(image, 10) == 0 &&
        u16(image, 24) == 8 && u16(image, 26) == 2 && u16(image, 28) == 0x10b,
        "Expected sectionless executable x86 Crinkler TINYHEADER");
    require(u32(image, 0x38) == 0x400000 && u32(image, 0x40) == 4,
        "Unexpected Crinkler image base or alignment");
    require(u16(image, 0x60) == 2 && u16(image, 0x62) == 0,
        "Expected Windows GUI without unsupported DLL characteristics");
    require(u32(image, 0x2c) < image.size() && u32(image, 0x2c) >= 0x1c,
        "Crinkler entry point is outside the file");
    require(u32(image, 0x54) >= image.size() && u32(image, 0x54) <= 0x7fc00000 && u32(image, 0x58) <= image.size(),
        "Invalid Crinkler image or header size");
}
}
