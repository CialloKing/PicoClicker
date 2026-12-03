#pragma once

#include "pe.h"

namespace pico
{
enum class Edition
{
    standard,
    lite,
    experimental,
    xpLite,
    xpExtreme,
    xpLegacy
};

struct ReleaseOptions
{
    fs::path root = ".";
    fs::path verificationReport;
    std::string sourceCommit;
    bool experimental = false;
    bool legacy = false;
    bool extreme = false;
};

void verifyReleaseImage(const Pe& pe, Edition edition, bool x64, bool lld, const fs::path& mapImage = {});
void verifyXpExtreme(ByteView image);
void packRelease(const ReleaseOptions& options);
}
