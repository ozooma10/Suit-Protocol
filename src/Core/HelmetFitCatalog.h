#pragma once

#include "Core/HelmetModelFits.h"

#include <filesystem>
#include <istream>
#include <map>
#include <memory>

namespace SuitProtocol
{
    // A startup snapshot. Entries own their strings; returned fits remain valid
    // until the next successful load. Failed loads leave the snapshot intact.
    class HelmetFitCatalog
    {
    public:
        bool LoadDirectory(const std::filesystem::path& directory, std::string& error);
        bool Load(std::istream& input, std::string& error);
        const HelmetModelFit* Find(std::string_view ground, std::string_view worn) const;
        bool Disabled(std::string_view ground, std::string_view worn) const;
        std::size_t Size() const noexcept { return m_entries.size(); }

    private:
        struct Entry
        {
            std::string id, ground, worn;
            HelmetModelFit fit{};
            bool disabled{};
        };
        using Entries = std::map<std::pair<std::string, std::string>, std::unique_ptr<Entry>>;
        static void Parse(std::istream& input, Entries& entries);
        Entries m_entries;
    };
}
