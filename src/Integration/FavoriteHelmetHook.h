#pragma once

namespace SuitProtocol::FavoriteHelmetHook
{
    // Hooks Starfield's FavoritesManager::UseQuickkey call sites so activating
    // the player's favorited standalone helmet toggles head <-> belt or equips
    // an unequipped helmet through the stow-to-head animation.
    bool Install();
}
