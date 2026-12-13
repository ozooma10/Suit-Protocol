#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace SuitProtocol
{
    // One snapshot per editor session. Commands identify a form in the snapshot,
    // never a mutable slot on a page. A suit can start without a helmet.
    class HelmetPicker
    {
    public:
        struct Item
        {
            std::uint32_t form;
            std::string name;
            bool owned;
        };
        enum Command { Open = 20, Close, Previous, Next, Choose = 100 };
        static constexpr int PageSize = 12;
        bool open{}, rebuilding{};
        int page{}, selected{ -1 };
        std::vector<Item> items;

        explicit HelmetPicker(bool includeUnowned = false) : showUnowned(includeUnowned) {}

        bool Add(std::uint32_t form, std::string name, bool owned)
        {
            if ((!owned && !showUnowned) || !form || name.empty() || items.size() > 65535 - Choose ||
                !seen.insert(form).second) return false;
            items.push_back({form, std::move(name), owned});
            return true;
        }

        void Finish(std::uint32_t equipped)
        {
            // BuildCatalog adds the equipped helmet first when there is one.
            // Otherwise sort the entire list and wait for an explicit choice.
            equippedForm = equipped;
            selected = !items.empty() && items.front().form == equipped ? 0 : -1;
            std::sort(items.begin() + (selected == 0 ? 1 : 0), items.end(), [](const Item& a, const Item& b) {
                if (a.owned != b.owned) return a.owned;
                return a.name == b.name ? a.form < b.form : a.name < b.name;
            });
            if (selected < 0) Request(Open, false);
        }

        bool IncludesUnowned() const { return showUnowned; }
        int Count() const { return static_cast<int>(items.size()); }
        int Pages() const { return (Count() + PageSize - 1) / PageSize; }
        std::uint32_t SelectedForm() const
        {
            return selected >= 0 && selected < Count() ? items[selected].form : 0;
        }
        bool IsEquipped() const { return equippedForm && SelectedForm() == equippedForm; }
        int SelectedSlot() const
        {
            return selected >= 0 && selected < Count() && selected / PageSize == page ? selected % PageSize : -1;
        }
        int Index(int slot) const
        {
            const int i = page * PageSize + slot;
            return slot >= 0 && slot < PageSize && i < Count() ? i : -1;
        }

        void StartRebuild()
        {
            open = true;
            rebuilding = !items.empty();
            page = 0;
        }

        bool AdvanceRebuild()
        {
            if (!rebuilding) return false;
            if (page + 1 < Pages()) { ++page; return true; }
            rebuilding = false;
            return false;
        }

        // Only commit a new selection after the preview clone attaches successfully.
        int Request(int command, bool dirty)
        {
            if (command == Close) { open = rebuilding = false; return -1; }
            if (rebuilding || dirty || items.empty()) return -1;
            if (!open) {
                if (command != Open) return -1;
                open = true;
                page = selected < 0 ? 0 : selected / PageSize;
            } else if (command == Previous && page > 0) --page;
            else if (command == Next && page + 1 < Pages()) ++page;
            else if (command >= Choose) {
                for (int slot = 0; slot < PageSize; ++slot)
                    if (Index(slot) == command - Choose) return command - Choose;
            }
            return -1;
        }

    private:
        bool showUnowned{};
        std::uint32_t equippedForm{};
        std::unordered_set<std::uint32_t> seen;
    };
}
