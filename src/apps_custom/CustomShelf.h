#pragma once

// Isolated registry for your custom apps in the third Home folder ("My Apps").
//
// Add new custom apps here -- you never need to edit CrossPlay files again.
// Titles must be <= shelf::MAX_ITEM_TITLE (24 chars) and every row must have
// a non-null 32px icon (checked at compile time by src/apps_local/Shelf.cpp).
//
// Included only by src/apps_local/Shelf.cpp.

#include "../apps_local/Shelf.h"
#include "../apps_local/ui/ToyboxIcons.h"
#include "hello/HelloCustomActivity.h"
#include "photoframe/PhotoFrameActivity.h"
#include "tempest/TempestActivity.h"

namespace custom_shelf {

// Title shown on the Home screen (Title Case, matching "Games" and "Apps").
static constexpr char kFolderTitle[] = "My Apps";

// Uses an existing UIIcon (UIIcon::Blocks) and Lucide mark (&icon_apps_32) so
// BaseTheme.h, LyraTheme.cpp, and tools_local/toybox/icons.txt stay untouched.
static constexpr UIIcon kFolderIcon = UIIcon::Blocks;
static constexpr const freeink::Icon* kFolderMark = &icon_apps_32;

// Append new custom apps here.
static constexpr shelf::Item kItems[] = {
    {"HELLO STICKY", &icon_apps_32, &HelloCustomActivity::create},
    {"PHOTO FRAME", &icon_wallpapers_32, &PhotoFrameActivity::create},
    {"TEMPEST", &icon_weather_32, &TempestActivity::create},
};

static constexpr int kItemCount = static_cast<int>(sizeof(kItems) / sizeof(shelf::Item));

}  // namespace custom_shelf
