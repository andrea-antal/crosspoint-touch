#pragma once

#include <functional>
#include <string>

#include "RecentBooksStore.h"

// Cover thumbnails for the home and Library grids.

bool gridCoverFailed(const std::string& path);

// Makes the thumbnail when the card has none at this height and sets
// book.coverBmpPath, which stays empty for a book without a usable cover.
// beforeSlowWork runs just before a cover is generated; false leaves it for later.
void loadGridCover(RecentBook& book, int height, const std::function<bool()>& beforeSlowWork);
