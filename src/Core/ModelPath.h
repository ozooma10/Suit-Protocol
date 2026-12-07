#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace SuitProtocol
{
    constexpr char PathChar(char c) noexcept
    {
        if (c == '\\') return '/';
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }

    inline bool StartsWithPath(std::string_view path, std::string_view prefix) noexcept
    {
        if (path.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i) {
            if (PathChar(path[i]) != prefix[i]) return false;
        }
        return true;
    }

    inline std::string_view StripModelPrefix(std::string_view path) noexcept
    {
        for (const auto prefix : { std::string_view{ "./" }, std::string_view{ "data/" }, std::string_view{ "meshes/" } }) {
            if (StartsWithPath(path, prefix)) path.remove_prefix(prefix.size());
        }
        return path;
    }

    inline bool SameModelPath(std::string_view a, std::string_view b) noexcept
    {
        a = StripModelPrefix(a);
        b = StripModelPrefix(b);
        if (a.empty() || a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (PathChar(a[i]) != PathChar(b[i])) return false;
        }
        return true;
    }

    inline std::string NormalizeModelPath(std::string_view path)
    {
        path = StripModelPrefix(path);
        std::string result;
        result.resize(path.size());
        for (std::size_t i = 0; i < path.size(); ++i) result[i] = PathChar(path[i]);
        return result;
    }
}
