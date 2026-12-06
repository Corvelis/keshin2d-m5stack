#pragma once

#include "AssetPack.h"
#include "Gestures.h"
#include "ModelAppearance.h"

namespace keshin2d {

enum class Menu { Closed, Acts, Hands, MoreHands, Hair };
enum class MenuAction { Transform, Act, Hand, Color, ShowHands, ShowMoreHands, ShowHair, Back };

struct MenuTile {
  Rect box{};
  MenuAction action{};
  unsigned index = 0;
};

inline bool buttonContains(Rect box, int x, int y, int slop = 0) {
  return x >= box.x - slop && x < box.x + box.w + slop &&
         y >= box.y - slop && y < box.y + box.h + slop;
}

class ActionMenuLayout {
public:
  static constexpr unsigned kHandsPerPage = 8;
  static_assert(kStageActionCount == 8 && std::size(kGestures) <= 2 * kHandsPerPage);

  void build(Menu page, int w, int h) {
    count_ = 0;
    if (page == Menu::Closed) return;
    const bool round = w >= 400 && w == h;
    const bool acts = page == Menu::Acts;
    const int gap = round ? 8 : 5;
    const int tileHeight = round ? 52 : 33;
    const int top = round ? (acts ? 126 : 109) : (acts ? 57 : 48);
    const int center = w / 2;
    const int gridWidth = std::min(w - 20, round ? 324 : 288);
    const int width = (gridWidth - gap) / 2;
    if (acts) {
      const int buttonWidth = round ? 280 : gridWidth;
      add({center - buttonWidth / 2, round ? 63 : 13, buttonWidth, round ? 54 : 38}, MenuAction::Transform);
    }
    const unsigned first = page == Menu::MoreHands ? kHandsPerPage : 0;
    const unsigned items = acts ? kStageActionCount : page == Menu::Hair ? std::size(kHairColors) :
        std::min(kHandsPerPage, unsigned(std::size(kGestures)) - first);
    const auto itemType = acts ? MenuAction::Act : page == Menu::Hair ? MenuAction::Color : MenuAction::Hand;
    for (unsigned i = 0; i < items; ++i) {
      const int x = center - gridWidth / 2 + int(i % 2) * (width + gap);
      add({x, top + int(i / 2) * (tileHeight + gap), width, tileHeight}, itemType, first + i);
    }
    const int footerWidth = round ? 288 : gridWidth;
    const int footerY = round ? h - 96 : h - 34;
    const int footerHeight = round ? 44 : 29;
    const int columns = acts ? 3 : page == Menu::Hair ? 1 : 2;
    const int cellWidth = (footerWidth - gap * (columns - 1)) / columns;
    int x = center - footerWidth / 2;
    const auto footer = [&](MenuAction action) {
      add({x, footerY, cellWidth, footerHeight}, action);
      x += cellWidth + gap;
    };
    if (acts) {
      footer(MenuAction::ShowHands);
      footer(MenuAction::ShowHair);
    } else if (page == Menu::Hands || page == Menu::MoreHands) {
      footer(page == Menu::Hands ? MenuAction::ShowMoreHands : MenuAction::ShowHands);
    }
    footer(MenuAction::Back);
  }

  unsigned count() const { return count_; }
  const MenuTile& tile(unsigned index) const { return tiles_[index]; }

  int hit(int x, int y) const {
    for (unsigned i = 0; i < count_; ++i) {
      if (buttonContains(tiles_[i].box, x, y)) return int(i);
    }
    return -1;
  }

private:
  MenuTile tiles_[kStageActionCount + 4]{};
  unsigned count_ = 0;

  void add(Rect box, MenuAction action, unsigned index = 0) {
    tiles_[count_++] = {box, action, index};
  }
};

class MenuPress {
public:
  void reset(bool contact) {
    down_ = contact;
    captured_ = highlighted_ = -1;
  }

  int highlighted() const { return highlighted_; }

  int update(const ActionMenuLayout& layout, bool down, int x, int y) {
    const int target = down ? layout.hit(x, y) : -1;
    int activate = -1;
    if (down && !down_) captured_ = target;
    if (down) {
      // Honor the tile picked on touch-down through a small finger shift.
      // A drag onto an adjacent tile cannot activate either tile.
      highlighted_ = captured_ >= 0 && (target == captured_ || target < 0) &&
          buttonContains(layout.tile(captured_).box, x, y, kReleaseSlop) ? captured_ : -1;
    } else if (down_) {
      activate = highlighted_;
      captured_ = highlighted_ = -1;
    }
    down_ = down;
    return activate;
  }

private:
  static constexpr int kReleaseSlop = 13;
  bool down_ = false;
  int captured_ = -1, highlighted_ = -1;
};

}  // namespace keshin2d
