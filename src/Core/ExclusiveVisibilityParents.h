#pragma once

#include <algorithm>
#include <utility>
#include <vector>

namespace SuitProtocol
{
	// Promote only containers whose children are already selected. A shared
	// helmet/body container and the actor boundary must never be revealed.
	// Readers fail closed; duplicate detection also stops malformed cycles.
	template <class T, class ParentReader, class ExclusiveCheck>
	void AppendExclusiveVisibilityParents(std::vector<T>& a_targets, const T& a_boundary,
		ParentReader&& a_parentOf, ExclusiveCheck&& a_exclusive)
	{
		constexpr std::size_t limit = 512;
		for (std::size_t i = 0; i < a_targets.size() && a_targets.size() < limit; ++i) {
			auto parent = a_parentOf(a_targets[i]);
			if (!parent || parent == a_boundary ||
				std::ranges::find(a_targets, parent) != a_targets.end()) continue;
			if (a_exclusive(parent, a_targets)) a_targets.push_back(std::move(parent));
		}
	}
}
