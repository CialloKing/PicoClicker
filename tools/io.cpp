#include "io.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace pico
{
void require(bool condition, std::string_view message)
{
    if (!condition)
    {
        throw std::runtime_error(std::string(message));
    }
}

std::string utf8(const fs::path& path)
{
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

Bytes readFile(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    require(file.is_open(), "Cannot read " + utf8(path));
    const auto length = file.tellg();
    require(length >= 0 && static_cast<Offset>(length) <= Bytes{}.max_size(),
        "Invalid file size for " + utf8(path));
    Bytes bytes(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!bytes.empty())
    {
        require(static_cast<bool>(file.read(reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()))), "Cannot read all of " + utf8(path));
    }
    return bytes;
}

void writeFile(const fs::path& path, ByteView bytes)
{
    static std::atomic<unsigned> sequence{};
    fs::path temporary;
    HANDLE file;
    do
    {
        temporary = path;
        temporary += L".pico-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(sequence++) + L".tmp";
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    while (file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS);
    require(file != INVALID_HANDLE_VALUE, "Cannot create temporary file for " + utf8(path));

    // Commit only a complete file so a failed build can still use its previous output.
    DWORD written = 0;
    const bool complete = bytes.size() <= MAXDWORD &&
        ::WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
        written == bytes.size();
    const bool closed = CloseHandle(file) != FALSE;
    if (!complete || !closed || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(temporary.c_str());
        throw std::runtime_error("Cannot write " + utf8(path));
    }
}

void writeFile(const fs::path& path, std::string_view value)
{
    writeFile(path, ByteView(reinterpret_cast<const std::uint8_t*>(value.data()), value.size()));
}

bool contains(Offset length, Offset offset, Offset count)
{
    return offset <= length && count <= length - offset;
}

ByteView slice(ByteView bytes, Offset offset, Offset count)
{
    require(contains(bytes.size(), offset, count), "Unexpected end of binary input");
    return bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(count));
}

bool isPadding(ByteView bytes, Offset offset, Offset count, bool code)
{
    return std::ranges::all_of(slice(bytes, offset, count), [code](std::uint8_t value)
    {
        return value == 0 || (code && value == 0xcc);
    });
}

Offset alignUp(Offset value, Offset alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

Offset stringEnd(ByteView bytes, Offset start, Offset limit)
{
    const auto range = slice(bytes, start, limit - start);
    return start + static_cast<Offset>(std::ranges::find(range, 0) - range.begin());
}

template<typename T>
static T readLittle(ByteView bytes, Offset offset)
{
    Offset value = 0;
    unsigned shift = 0;
    for (const auto byte : slice(bytes, offset, sizeof(T)))
    {
        value |= static_cast<Offset>(byte) << shift;
        shift += 8;
    }
    return static_cast<T>(value);
}

std::uint16_t u16(ByteView bytes, Offset offset)
{
    return readLittle<std::uint16_t>(bytes, offset);
}

std::uint32_t u32(ByteView bytes, Offset offset)
{
    return readLittle<std::uint32_t>(bytes, offset);
}

std::uint64_t u64(ByteView bytes, Offset offset)
{
    return readLittle<std::uint64_t>(bytes, offset);
}

template<typename T>
static void writeLittle(Bytes& bytes, Offset offset, Offset value)
{
    require(value <= (std::numeric_limits<T>::max)() && contains(bytes.size(), offset, sizeof(T)),
        "Binary field out of range");
    for (std::size_t index = 0; index < sizeof(T); ++index)
    {
        bytes[static_cast<std::size_t>(offset) + index] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}

void put16(Bytes& bytes, Offset offset, Offset value)
{
    writeLittle<std::uint16_t>(bytes, offset, value);
}

void put32(Bytes& bytes, Offset offset, Offset value)
{
    writeLittle<std::uint32_t>(bytes, offset, value);
}

void copyBytes(Bytes& dst, Offset target, ByteView src, Offset start, Offset count)
{
    const auto data = slice(src, start, count);
    require(contains(dst.size(), target, count), "Binary copy out of range");
    if (!data.empty())
    {
        std::memmove(dst.data() + target, data.data(), data.size());
    }
}

void clearBytes(Bytes& bytes, Offset start, Offset count)
{
    require(contains(bytes.size(), start, count), "Binary clear out of range");
    if (count != 0)
    {
        std::memset(bytes.data() + start, 0, static_cast<std::size_t>(count));
    }
}
}
