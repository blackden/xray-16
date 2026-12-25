#pragma once

#include <cstddef>
#include <cstdint>

namespace xray::fuzz
{
void InitCoreOnce();
int RunIniFile(const uint8_t* data, size_t size);
int RunXmlEncoding(const uint8_t* data, size_t size);
int RunLevelNode(const uint8_t* data, size_t size);
int RunVfsHeader(const uint8_t* data, size_t size);
} // namespace xray::fuzz
