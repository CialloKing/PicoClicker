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
            const bool experimental = mode == L"experimental" || mode == L"xp";
            pico::require(mode == L"standard" || mode == L"lite" || experimental,
                "Expected PE mode standard, lite, experimental or xp");
            const pico::fs::path input(argv[3]);
            const pico::fs::path destination(argv[4]);
            pico::require(!experimental || !pico::fs::exists(destination) ||
                !pico::fs::equivalent(input, destination), "The experimental PE needs a separate output file");
            const auto image = pico::readFile(argv[3]);
            if (experimental)
            {
                pico::writeFile(destination, pico::compactExperimentalPe(image, mode == L"xp"));
            }
            else
            {
                const auto output = pico::compactPe(image, mode == L"lite");
                pico::writeFile(destination, output ? pico::ByteView(*output) : pico::ByteView(image));
            }
            return 0;
        }
        std::cerr << "Usage: PicoClickerTools extract-dialog <raw|words|xp> <input.res> <output>\n"
                  << "       PicoClickerTools compact-pe <standard|lite|experimental|xp> <linked.exe> <output.exe>\n";
        return 1;
    }
    catch (const std::exception& error)
    {
        std::cerr << "PicoClickerTools: " << error.what() << '\n';
        return 1;
    }
}
