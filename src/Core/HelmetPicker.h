#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace SuitProtocol
{
    // One snapshot per editor session. Commands identify a form in the snapshot,
    // never a mutable slot on a page. Index zero is the equipped helmet.
    class HelmetPicker
    {
    public:
        struct Item
        {
            std::uint32_t form;
            std::string name;
            bool owned;
        };
        enum Command { Open = 20, Close, Inventory, All, Previous, Next, Rebuild, StopRebuild, Choose = 100 };
        static constexpr int PageSize = 12;
        bool open{}, all{}, rebuilding{};
        int page{}, selected{};
        std::vector<Item> items;

        void Add(std::uint32_t form, std::string name, bool owned)
        {
            if (!form || name.empty() || items.size() > 65535 - Choose || !seen.insert(form).second) return;
            items.push_back({form, std::move(name), owned});
        }

        void Finish()
        {
            if (items.empty()) return;
            std::sort(items.begin() + 1, items.end(), [](const Item& a, const Item& b) {
                return a.name == b.name ? a.form < b.form : a.name < b.name;
            });
            inventory.clear();
            for (int i = 0; i < static_cast<int>(items.size()); ++i)
                if (items[i].owned) inventory.push_back(i);
        }

        int Count(bool everything) const { return static_cast<int>(everything ? items.size() : inventory.size()); }
        int Pages() const { return (Count(all) + PageSize - 1) / PageSize; }
        int Index(int slot) const
        {
            const int i = page * PageSize + slot;
            if (slot < 0 || slot >= PageSize || i >= Count(all)) return -1;
            return all ? i : inventory[i];
        }

        // The full catalog is a temporary view. Never replace the user's
        // selection, and restore the exact tab and page even after cancellation.
        bool AdvanceRebuild()
        {
            if (!rebuilding) return false;
            if (page + 1 < Pages()) { ++page; return true; }
            EndRebuild();
            return false;
        }

        // Only commit a new selection after the preview clone attaches successfully.
        int Request(int command, bool dirty)
        {
            if (command == Close || command == StopRebuild) {
                if (rebuilding) EndRebuild();
                if (command == Close) open = false;
                return -1;
            }
            if (rebuilding) return -1;
            if (dirty || items.empty()) return -1;
            if (!open) {
                if (command != Open) return -1;
                open = true;
                if (!items[selected].owned) all = true;
                page = all ? selected / PageSize :
                    static_cast<int>(std::ranges::find(inventory, selected) - inventory.begin()) / PageSize;
            } else if (command == Rebuild) {
                savedAll = all;
                savedPage = page;
                rebuilding = all = true;
                page = 0;
            } else if (command == Inventory || command == All) {
                all = command == All;
                page = 0;
            } else if (command == Previous && page > 0) --page;
            else if (command == Next && page + 1 < Pages()) ++page;
            else if (command >= Choose) {
                for (int slot = 0; slot < PageSize; ++slot) {
                    if (Index(slot) == command - Choose) return command - Choose;
                }
            }
            return -1;
        }

    private:
        void EndRebuild()
        {
            rebuilding = false;
            all = savedAll;
            page = savedPage;
        }

        bool savedAll{};
        int savedPage{};
        std::unordered_set<std::uint32_t> seen;
        std::vector<int> inventory;
    };
}
