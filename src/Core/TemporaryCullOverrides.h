#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace SuitProtocol
{
	// T is an owning object reference in the runtime. Store only changes we
	// actually make, and preserve the first prior value across native rewrites.
	// Both hair-hide and hood-show use this ownership/cleanup contract.
	template <class T>
	class TemporaryCullOverrides
	{
	public:
		struct RestoreResult { std::size_t attempted{}; std::size_t restored{}; };

		template <class Setter>
		bool Apply(const T& a_object, bool a_current, bool a_desired, Setter&& a_set)
		{
			if (a_current == a_desired || !a_set(a_object, a_desired)) return false;
			if (std::ranges::any_of(_entries, [&](const auto& entry) { return entry.object == a_object; })) return false;
			_entries.push_back({ a_object, a_current });
			return true; // Newly acquired override, suitable for one diagnostic.
		}

		template <class Predicate, class Setter>
		RestoreResult RestoreWhere(Predicate&& a_matches, Setter&& a_set)
		{
			RestoreResult result;
			std::erase_if(_entries, [&](const auto& entry) {
				if (!a_matches(entry.object)) return false;
				++result.attempted;
				if (!a_set(entry.object, entry.original)) return false;
				++result.restored;
				return true; // Retain failed restores for the next permitted tick.
			});
			return result;
		}

		template <class Setter>
		RestoreResult Restore(Setter&& a_set)
		{
			return RestoreWhere([](const T&) { return true; }, a_set);
		}

		// Successful handoff to a new owner: keep the current renderer state,
		// release our saved original value, and never restore it afterwards.
		template <class Predicate>
		std::size_t RelinquishWhere(Predicate&& a_matches)
		{
			return std::erase_if(_entries, [&](const auto& entry) { return a_matches(entry.object); });
		}

		void Discard() { _entries.clear(); } // Retired world: no engine writes.
		[[nodiscard]] std::size_t Size() const { return _entries.size(); }

	private:
		struct Entry { T object; bool original; };
		std::vector<Entry> _entries;
	};
}
