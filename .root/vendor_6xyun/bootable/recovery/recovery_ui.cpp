/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <memory>
#include <string>
#include <vector>

#include <recovery_ui/device.h>
#include <recovery_ui/screen_ui.h>

namespace {

// A scrollable TextMenu clamps the selection at the boundaries instead of
// wrapping around, which drops the familiar "down from the last item returns to
// the first one" behaviour. Wrap explicitly, but still delegate in-range moves to
// TextMenu::Select() so menu_start_ keeps following the selection.
class WrapTextMenu : public TextMenu {
 public:
  using TextMenu::TextMenu;

  int Select(int sel) override {
    const int count = static_cast<int>(ItemsCount());
    if (count <= 0) {
      return 0;
    }
    if (sel >= 0 && sel < count) {
      return TextMenu::Select(sel);
    }

    // Wrap around. TextMenu::Select() shifts the visible window by one item per
    // call, so re-select the boundary item until it is inside the window; the
    // item count bounds the loop.
    const int target = (sel < 0) ? count - 1 : 0;
    int result = TextMenu::Select(target);
    for (int i = 0; i < count; ++i) {
      if (static_cast<size_t>(target) >= MenuStart() && static_cast<size_t>(target) < MenuEnd()) {
        break;
      }
      result = TextMenu::Select(target);
    }
    return result;
  }
};

// The Raspberry Pi 7" panel is 800x480. With the default layout every text line
// is char_height_ + 4 = 26px, the title alone (the fingerprint split on ':' plus
// "Android Recovery") takes 104px, and the 13 menu items plus the help message
// and the horizontal rules need about 484px -- the last entries end up below the
// bottom edge and are never drawn.
//
// So:
//   * use the scrollable menu so overflow is reachable with the volume keys and
//     the menu reports "Current item: x/y";
//   * trim the title to two lines ("Android Recovery" and the version line),
//     which frees 52px;
//   * size the menu from the pixels actually left on screen, so DrawItems is
//     never asked to draw past the bottom edge.
class OrangePiUI : public ::ScreenRecoveryUI {
 public:
  OrangePiUI() : ::ScreenRecoveryUI(/* scrollable_menu */ true) {}

  void SetTitle(const std::vector<std::string>& lines) override {
    // ro.build.fingerprint is split on ':' by recovery: {"Android Recovery",
    // "<product>", "<version>", "<build type/tags>"}. Keep the version line
    // (it carries the build id) and drop the rest to save two rows.
    if (lines.size() > 2) {
      ::ScreenRecoveryUI::SetTitle({lines[0], lines[2]});
    } else {
      ::ScreenRecoveryUI::SetTitle(lines);
    }
  }

 protected:
  std::unique_ptr<Menu> CreateMenu(const std::vector<std::string>& text_headers,
                                   const std::vector<std::string>& text_items,
                                   size_t initial_selection) const override {
    if (text_rows_ == 0 || text_cols_ <= 1) {
      return nullptr;
    }

    const int line = char_height_ + 4;
    int used = margin_height_;
    used += static_cast<int>(title_lines_.size()) * line;
    used += static_cast<int>(GetMenuHelpMessage().size()) * line;
    used += static_cast<int>(text_headers.size()) * line;
    used += 2 * line;  // the "Current item: x/y" line and one line of slack
    used += 20;        // the rules drawn above and below the items

    int rows = (ScreenHeight() - used) / line;
    if (rows < 2) {
      rows = 2;
    }

    return std::make_unique<WrapTextMenu>(/* scrollable */ true, static_cast<size_t>(rows),
                                          text_cols_ - 1, text_headers, text_items, initial_selection,
                                          char_height_, *this);
  }
};

}  // namespace

Device* make_device() {
  return new Device(new OrangePiUI());
}