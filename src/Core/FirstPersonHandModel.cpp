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
    View take(size_t n)
    {
        if (n > rest.size())
            throw std::runtime_error("truncated ground NIF");
        auto part = rest.first(n);
        rest = rest.subspan(n);
        return part;
    }
    template <class T> T get()
    {
        T result;
        auto part = take(sizeof(T));
        std::memcpy(&result, part.data(), sizeof(T));
        return result;
    }
    std::string string()
    {
        auto part = take(get<uint32_t>());
        return std::string(reinterpret_cast<const char *>(part.data()), part.size());
    }
};
template <class T> void put(Bytes &out, T n)
{
    auto p = reinterpret_cast<const uint8_t *>(&n);
    out.insert(out.end(), p, p + sizeof(T));
}
void append(Bytes &out, View bytes)
{
    out.insert(out.end(), bytes.begin(), bytes.end());
}
void putString(Bytes &out, const std::string &s)
{
    put(out, static_cast<uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}
unsigned intern(std::vector<std::string> &table, const std::string &value)
{
    auto it = std::find(table.begin(), table.end(), value);
    if (it != table.end())
        return static_cast<unsigned>(it - table.begin());
    table.push_back(value);
    return static_cast<unsigned>(table.size() - 1);
}
} // namespace
std::vector<uint8_t> MakeHandModel(View nif)
{
    Reader in{nif};
    constexpr std::string_view magic = "Gamebryo File Format, Version 20.2.0.7\n";
    auto signature = in.take(magic.size());
    if (!std::equal(signature.begin(), signature.end(), magic.begin()) || in.get<uint32_t>() != 0x14020007 ||
        in.get<uint8_t>() != 1 || in.get<uint32_t>() != 12)
        throw std::runtime_error("unsupported ground NIF");
    const size_t countOffset = nif.size() - in.rest.size();
    const auto count = in.get<uint32_t>(), version = in.get<uint32_t>();
    if (!count || count > 65535 || version < 170 || version > 180)
        throw std::runtime_error("unsupported ground NIF table");
    in.take(in.get<uint8_t>());
    in.take(4);
    in.take(in.get<uint8_t>());
    in.take(in.get<uint8_t>());
    const auto headerSize = nif.size() - in.rest.size();
    const auto typeCount = in.get<uint16_t>();
    if (!typeCount || typeCount > 4096)
        throw std::runtime_error("invalid NIF block types");
    std::vector<std::string> types, strings;
    for (unsigned i = 0; i < typeCount; ++i)
        types.push_back(in.string());
    std::vector<uint16_t> ids;
    for (unsigned i = 0; i < count; ++i)
        ids.push_back(in.get<uint16_t>());
    std::vector<uint32_t> sizes;
    for (unsigned i = 0; i < count; ++i)
        sizes.push_back(in.get<uint32_t>());
    const auto stringCount = in.get<uint32_t>();
    auto maxLength = in.get<uint32_t>();
    if (stringCount > 100000)
        throw std::runtime_error("invalid NIF string table");
    for (unsigned i = 0; i < stringCount; ++i)
        strings.push_back(in.string());
    if (in.get<uint32_t>() != 0)
        throw std::runtime_error("grouped ground NIF");
    std::vector<View> blocks;
    for (auto size : sizes)
        blocks.push_back(in.take(size));
    auto footer = in.rest;
    if (in.get<uint32_t>() != 1)
        throw std::runtime_error("multiple ground NIF roots");
    auto root = in.get<uint32_t>();
    if (!in.rest.empty() || (types.at(ids.at(root)) != "NiNode" && types.at(ids.at(root)) != "BSFadeNode"))
        throw std::runtime_error("unsupported ground root");
    Reader node{blocks.at(root)};
    node.take(4);
    auto extraCount = node.get<uint32_t>();
    std::vector<uint32_t> extras;
    for (unsigned i = 0; i < extraCount; ++i)
    {
        const auto id = node.get<uint32_t>();
        if (id == std::numeric_limits<uint32_t>::max())
            continue;
        if (types.at(ids.at(id)) == "NiStringExtraData")
        {
            Reader extra{blocks.at(id)};
            const auto name = extra.get<uint32_t>();
            if (name != std::numeric_limits<uint32_t>::max() && strings.at(name) == "Prn")
                continue;
        }
        extras.push_back(id);
    }
    extras.push_back(count);
    Bytes fixed;
    put(fixed, intern(strings, "SuitProtocol_AnimatedHelmet"));
    put(fixed, static_cast<uint32_t>(extras.size()));
    for (auto id : extras)
        put(fixed, id);
    append(fixed, node.take(56)); // Controller, flags, translation and rotation.
    node.take(sizeof(float));
    // AnimObjDraw can render before the frame drain applies the grip and opacity.
    // Keep the prop out of sight until DrawHand supplies its fitted transform.
    put(fixed, 0.0001F);
    node.take(4);
    put(fixed, uint32_t(-1)); // A held visual has no collision.
    append(fixed, node.rest);
    blocks[root] = fixed;
    Bytes attachment;
    put(attachment, intern(strings, "Prn"));
    put(attachment, intern(strings, "R_AnimObject1"));
    ids.push_back(static_cast<uint16_t>(intern(types, "NiStringExtraData")));
    blocks.push_back(attachment);
    Bytes out;
    append(out, nif.first(countOffset));
    put(out, count + 1);
    append(out, nif.subspan(countOffset + 4, headerSize - countOffset - 4));
    put(out, static_cast<uint16_t>(types.size()));
    for (const auto &s : types)
        putString(out, s);
    for (auto id : ids)
        put(out, id);
    for (auto block : blocks)
        put(out, static_cast<uint32_t>(block.size()));
    put(out, static_cast<uint32_t>(strings.size()));
    for (const auto &s : strings)
        maxLength = std::max(maxLength, static_cast<uint32_t>(s.size()));
    put(out, maxLength);
    for (const auto &s : strings)
        putString(out, s);
    put(out, 0u);
    for (auto block : blocks)
        append(out, block);
    append(out, footer);
    return out;
}
} // namespace SuitProtocol
