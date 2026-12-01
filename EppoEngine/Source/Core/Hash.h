#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace Eppo
{
    class Hash
    {
    public:
        static auto GenerateFnv(const std::string& contents) -> uint64_t;

        // Plain 64-bit FNV-1a over raw bytes. Pass a previous result as the seed to hash several ranges as one.
        static constexpr uint64_t FnvOffsetBasis = 0xcbf29ce484222325;
        static auto GenerateFnv(std::span<const uint8_t> bytes, uint64_t seed = FnvOffsetBasis) -> uint64_t;
    };
}