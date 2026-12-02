#include "dialog.h"
#include "pe.h"

#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc == 5 && std::wstring_view(argv[1]) == L"extract-dialog")
        {
            const std::wstring_view format(argv[2]);
            pico::require(format == L"raw" || format == L"words" || format == L"xp",
                "Expected dialog format raw, words or xp");
            const auto mode = format == L"raw" ? pico::DialogFormat::raw :
                format == L"words" ? pico::DialogFormat::words : pico::DialogFormat::xp;
            pico::extractDialog(argv[3], argv[4], mode);
            return 0;
        }
        if (argc == 5 && std::wstring_view(argv[1]) == L"compact-pe")
        {
            const std::wstring_view mode(argv[2]);
            pico::require(mode == L"standard" || mode == L"lite", "Expected PE mode standard or lite");
            const auto image = pico::readFile(argv[3]);
            const auto output = pico::compactPe(image, mode == L"lite");
            pico::writeFile(argv[4], output ? pico::ByteView(*output) : pico::ByteView(image));
            return 0;
        }
        std::cerr << "Usage: PicoClickerTools extract-dialog <raw|words|xp> <input.res> <output>\n"
                  << "       PicoClickerTools compact-pe <standard|lite> <linked.exe> <output.exe>\n";
        return 1;
    }
    catch (const std::exception& error)
    {
        std::cerr << "PicoClickerTools: " << error.what() << '\n';
        return 1;
    }
}
