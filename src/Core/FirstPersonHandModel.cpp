#include "Core/FirstPersonHandModel.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace SuitProtocol
{
    namespace
    {
        using Bytes = std::vector<std::uint8_t>;
        using View = std::span<const std::uint8_t>;
        struct Reader
        {
            View rest;
            View Take(size_t n)
            {
                if (n > rest.size()) throw std::runtime_error("truncated ground NIF");
                auto part = rest.first(n);
                rest = rest.subspan(n);
                return part;
            }
            template <class T> T Get()
            {
                T result;
                auto part = Take(sizeof(T));
                std::memcpy(&result, part.data(), sizeof(T));
                return result;
            }
            std::string String()
            {
                auto part = Take(Get<uint32_t>());
                return std::string(reinterpret_cast<const char*>(part.data()), part.size());
            }
        };
        template <class T> void Put(Bytes& out, T n)
        {
            auto p = reinterpret_cast<const uint8_t*>(&n);
            out.insert(out.end(), p, p + sizeof(T));
        }
        void Append(Bytes& out, View bytes)
        {
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
        void PutString(Bytes& out, const std::string& s)
        {
            Put(out, static_cast<uint32_t>(s.size()));
            out.insert(out.end(), s.begin(), s.end());
        }
        unsigned Intern(std::vector<std::string>& table, const std::string& value)
        {
            auto it = std::find(table.begin(), table.end(), value);
            if (it != table.end()) return static_cast<unsigned>(it - table.begin());
            table.push_back(value);
            return static_cast<unsigned>(table.size() - 1);
        }
    } // namespace
    std::vector<uint8_t> MakeHandModel(View nif)
    {
        Reader in{ nif };
        constexpr std::string_view magic = "Gamebryo File Format, Version 20.2.0.7\n";
        auto signature = in.Take(magic.size());
        if (!std::equal(signature.begin(), signature.end(), magic.begin()) || in.Get<uint32_t>() != 0x14020007 || in.Get<uint8_t>() != 1 ||
            in.Get<uint32_t>() != 12)
            throw std::runtime_error("unsupported ground NIF");
        const size_t countOffset = nif.size() - in.rest.size();
        const auto count = in.Get<uint32_t>(), version = in.Get<uint32_t>();
        if (!count || count > 65535 || version < 170 || version > 180) throw std::runtime_error("unsupported ground NIF table");
        in.Take(in.Get<uint8_t>());
        in.Take(4);
        in.Take(in.Get<uint8_t>());
        in.Take(in.Get<uint8_t>());
        const auto headerSize = nif.size() - in.rest.size();
        const auto typeCount = in.Get<uint16_t>();
        if (!typeCount || typeCount > 4096) throw std::runtime_error("invalid NIF block types");
        std::vector<std::string> types, strings;
        types.reserve(typeCount + 1);
        for (unsigned i = 0; i < typeCount; ++i) types.push_back(in.String());
        std::vector<uint16_t> ids;
        ids.reserve(count + 1);
        for (unsigned i = 0; i < count; ++i) ids.push_back(in.Get<uint16_t>());
        std::vector<uint32_t> sizes;
        sizes.reserve(count);
        for (unsigned i = 0; i < count; ++i) sizes.push_back(in.Get<uint32_t>());
        const auto stringCount = in.Get<uint32_t>();
        auto maxLength = in.Get<uint32_t>();
        if (stringCount > 100000) throw std::runtime_error("invalid NIF string table");
        strings.reserve(stringCount + 3);
        for (unsigned i = 0; i < stringCount; ++i) strings.push_back(in.String());
        if (in.Get<uint32_t>() != 0) throw std::runtime_error("grouped ground NIF");
        std::vector<View> blocks;
        blocks.reserve(count + 1);
        for (auto size : sizes) blocks.push_back(in.Take(size));
        auto footer = in.rest;
        if (in.Get<uint32_t>() != 1) throw std::runtime_error("multiple ground NIF roots");
        auto root = in.Get<uint32_t>();
        if (!in.rest.empty() || (types.at(ids.at(root)) != "NiNode" && types.at(ids.at(root)) != "BSFadeNode"))
            throw std::runtime_error("unsupported ground root");
        Reader node{ blocks.at(root) };
        node.Take(4);
        auto extraCount = node.Get<uint32_t>();
        std::vector<uint32_t> extras;
        extras.reserve(extraCount + 1);
        for (unsigned i = 0; i < extraCount; ++i) {
            const auto id = node.Get<uint32_t>();
            if (id == std::numeric_limits<uint32_t>::max()) continue;
            if (types.at(ids.at(id)) == "NiStringExtraData") {
                Reader extra{ blocks.at(id) };
                const auto name = extra.Get<uint32_t>();
                if (name != std::numeric_limits<uint32_t>::max() && strings.at(name) == "Prn") continue;
            }
            extras.push_back(id);
        }
        extras.push_back(count);
        Bytes fixed;
        fixed.reserve(blocks[root].size() + 8);
        Put(fixed, Intern(strings, "SuitProtocol_AnimatedHelmet"));
        Put(fixed, static_cast<uint32_t>(extras.size()));
        for (auto id : extras) Put(fixed, id);
        Append(fixed, node.Take(56)); // Controller, flags, translation and rotation.
        node.Take(sizeof(float));
        // AnimObjDraw can render before the frame drain applies the grip and opacity.
        // Keep the prop out of sight until DrawHand supplies its fitted transform.
        Put(fixed, 0.0001F);
        node.Take(4);
        Put(fixed, uint32_t(-1)); // A held visual has no collision.
        Append(fixed, node.rest);
        blocks[root] = fixed;
        Bytes attachment;
        Put(attachment, Intern(strings, "Prn"));
        Put(attachment, Intern(strings, "R_AnimObject1"));
        ids.push_back(static_cast<uint16_t>(Intern(types, "NiStringExtraData")));
        blocks.push_back(attachment);
        Bytes out;
        out.reserve(nif.size() + 128);
        Append(out, nif.first(countOffset));
        Put(out, count + 1);
        Append(out, nif.subspan(countOffset + 4, headerSize - countOffset - 4));
        Put(out, static_cast<uint16_t>(types.size()));
        for (const auto& s : types) PutString(out, s);
        for (auto id : ids) Put(out, id);
        for (auto block : blocks) Put(out, static_cast<uint32_t>(block.size()));
        Put(out, static_cast<uint32_t>(strings.size()));
        for (const auto& s : strings) maxLength = std::max(maxLength, static_cast<uint32_t>(s.size()));
        Put(out, maxLength);
        for (const auto& s : strings) PutString(out, s);
        Put(out, 0u);
        for (auto block : blocks) Append(out, block);
        Append(out, footer);
        return out;
    }
} // namespace SuitProtocol
