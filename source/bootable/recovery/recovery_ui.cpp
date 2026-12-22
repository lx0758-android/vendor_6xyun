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

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <minui/minui.h>
#include <recovery_ui/device.h>
#include <recovery_ui/screen_ui.h>

namespace {

// OrangePi-3B 使用 7 寸 800x480 面板。LineageOS recovery 默认布局把 256x160 的
// Logo 和 22px 系统字体放在顶部，再叠加菜单项自身的上下大内边距，菜单区只剩
// 约一半屏幕。这里在设备侧子类中分两行排布 Logo 与标题，并适度压缩菜单行：
//   * 顶部 178px 标题栏：第一行居中显示 208x130 缩小 Logo（子菜单改为返回图标），
//     下方居中显示 14px 菜单字体标题（最多 2 行），Logo 与标题分行不遮挡；
//   * 菜单项内边距改为 12px、间距 4px，单行约 38px 高，高亮条与点击区域更大；
//   * 重写触摸命中测试，使返回图标 hitbox 与新标题栏位置一致；
//   * 重写滚动条绘制，轨道与滑块严格对齐菜单列表首项到末项的范围；
//   * 菜单显示期间不再把日志缓冲区文字叠画在菜单下方，避免视觉拥挤/重叠。
//
// 缩放 Logo 使用逐像素 gr_blit 最近邻采样，不引入新的资源文件或上游改动。
constexpr int kLogoWidth = 208;
constexpr int kLogoHeight = 130;
constexpr int kLogoX = 12;
constexpr int kLogoY = 4;
constexpr int kTitleY = kLogoY + kLogoHeight + 4;
constexpr int kTitleLineHeight = 18;
constexpr int kHeaderHeight = kTitleY + 2 * kTitleLineHeight + 4;
constexpr int kMenuPadding = 12;
constexpr int kMenuSpacing = 4;
constexpr int kMaxTitleLines = 2;

void DrawScaledSurface(const GRSurface* src, int dst_w, int dst_h, int dx, int dy) {
  if (src == nullptr || dst_w <= 0 || dst_h <= 0) {
    return;
  }
  int src_w = static_cast<int>(gr_get_width(src));
  int src_h = static_cast<int>(gr_get_height(src));
  if (src_w <= 0 || src_h <= 0) {
    return;
  }

  for (int y = 0; y < dst_h; ++y) {
    int sy = (y * src_h) / dst_h;
    for (int x = 0; x < dst_w; ++x) {
      int sx = (x * src_w) / dst_w;
      gr_blit(src, sx, sy, 1, 1, dx + x, dy + y);
    }
  }
}

class OrangePiUI : public ::ScreenRecoveryUI {
 public:
  OrangePiUI() = default;

  void SetTitle(const std::vector<std::string>& lines) override {
    if (lines.size() > static_cast<size_t>(kMaxTitleLines)) {
      ::ScreenRecoveryUI::SetTitle({lines[0], lines[1]});
    } else {
      ::ScreenRecoveryUI::SetTitle(lines);
    }
  }

  int MenuItemPadding() const override {
    return kMenuPadding;
  }

  int MenuItemHeight() const override {
    return menu_char_height_ + 2 * MenuItemPadding();
  }

  int MenuItemSpacing() const override {
    return kMenuSpacing;
  }

 protected:
  std::unique_ptr<Menu> CreateMenu(const std::vector<std::string>& text_headers,
                                   const std::vector<std::string>& text_items,
                                   size_t initial_selection) const override {
    if (text_rows_ == 0 || text_cols_ <= 1 || !menu_draw_funcs_) {
      return nullptr;
    }

    const int menu_char_width = MenuCharWidth();
    if (menu_char_width <= 0) {
      return nullptr;
    }
    const int menu_cols = (ScreenWidth() - margin_width_ * 2 - kMenuIndent) / menu_char_width;
    if (menu_cols <= 0) {
      return nullptr;
    }

    auto menu = std::make_unique<TextMenu>(/* wrappable */ true, static_cast<size_t>(menu_cols),
                                           text_headers, text_items, initial_selection,
                                           MenuCharHeight(), *menu_draw_funcs_);
    text_menu_ = menu.get();
    return menu;
  }

  int SelectMenu(const Point& p) override {
    Point point;
    const auto scaleX = static_cast<double>(p.x()) / ScreenWidth();
    const auto scaleY = static_cast<double>(p.y()) / ScreenHeight();

    switch (gr_touch_rotation()) {
      case GRRotation::NONE:
        point.x(ScreenWidth() * scaleX);
        point.y(ScreenHeight() * scaleY);
        break;
      case GRRotation::RIGHT:
        point.x(ScreenWidth() * scaleY);
        point.y(ScreenHeight() - (ScreenHeight() * scaleX));
        break;
      case GRRotation::DOWN:
        point.x(ScreenWidth() - (ScreenWidth() * scaleX));
        point.y(ScreenHeight() - (ScreenHeight() * scaleY));
        break;
      case GRRotation::LEFT:
        point.x(ScreenWidth() - (ScreenWidth() * scaleY));
        point.y(ScreenHeight() * scaleX);
        break;
    }

    point.x(point.x() - gr_overscan_offset_x());
    point.y(point.y() - gr_overscan_offset_y());

    int new_sel = Device::kNoAction;
    std::lock_guard<std::mutex> lg(updateMutex);
    if (menu_) {
      if (!menu_->IsMain()) {
        const int icon_w = static_cast<int>(gr_get_width(back_icon_.get()));
        const int icon_h = static_cast<int>(gr_get_height(back_icon_.get()));
        const int icon_x = kLogoX;
        const int icon_y = (kHeaderHeight - icon_h) / 2;
        if (point.x() >= icon_x && point.x() <= icon_x + icon_w && point.y() >= icon_y &&
            point.y() <= icon_y + icon_h) {
          return Device::kGoBack;
        }
      }

      const int menu_item_height = MenuItemHeight();
      const int menu_item_height_with_spacing = menu_item_height + MenuItemSpacing();
      if (point.y() >= menu_start_y_ &&
          point.y() < menu_start_y_ + menu_->ItemsCount() * menu_item_height_with_spacing) {
        int old_sel = menu_->selection();
        int relative_sel = (point.y() - menu_start_y_) / menu_item_height_with_spacing;
        int menu_item_start_y = menu_start_y_ + (relative_sel * menu_item_height_with_spacing);
        if (point.y() > menu_item_start_y + menu_item_height) {
          // The touch is in the spacing area between two menu items.
          return Device::kNoAction;
        }
        new_sel = menu_->SelectVisible(relative_sel);
        if (new_sel != -1 && new_sel != old_sel) {
          update_screen_locked();
        }
      }
    }
    return new_sel;
  }

  void DrawScrollBar(int y, int height) const override {
    if (text_menu_ == nullptr) {
      ::ScreenRecoveryUI::DrawScrollBar(y, height);
      return;
    }

    const size_t total = text_menu_->ItemsCount();
    const size_t visible = text_menu_->MenuEnd() - text_menu_->MenuStart();
    if (visible == 0 || total <= visible) {
      return;
    }

    const int step = MenuItemHeight() + MenuItemSpacing();
    const int track_y = menu_start_y_;
    const int track_h = static_cast<int>(visible) * step - MenuItemSpacing();
    if (track_h <= 0) {
      return;
    }

    const int thumb_h =
        std::max(MenuItemHeight(), static_cast<int>(track_h * visible / total));
    const size_t max_start = total - visible;
    const size_t start = text_menu_->MenuStart();
    const int travel = std::max(0, track_h - thumb_h);
    const int thumb_y =
        track_y + (max_start == 0 ? 0 : static_cast<int>(start * travel / max_start));

    SetColor(UIElement::MENU_BG);
    ::ScreenRecoveryUI::DrawScrollBar(track_y, track_h);
    SetColor(UIElement::SCROLLBAR);
    ::ScreenRecoveryUI::DrawScrollBar(thumb_y, thumb_h);
  }

  void draw_menu_and_text_buffer_locked(
      const std::vector<std::string>& help_message) override {
    int y = margin_height_;

    if (menu_) {
      DrawHeaderLocked();
      y += kHeaderHeight;

      const int x = margin_width_ + kMenuIndent;
      y += menu_->DrawHeader(x, y);
      menu_start_y_ = y + 12;  // TextMenu::DrawItems 开头保留同样的分隔间距
      menu_->SetMenuHeight(std::max(0, ScreenHeight() - menu_start_y_));
      y += menu_->DrawItems(x, y, ScreenWidth(), IsLongPress());

      if (!help_message.empty()) {
        y -= MenuItemSpacing();
        y += 12;
        SetColor(UIElement::INFO);
        y += DrawTextLines(x, y, help_message);
      }
    }

    // 菜单显示期间不叠画日志缓冲区，避免小屏上菜单与日志相互挤压/重叠；
    // 查看日志时 menu_ 为空，仍按父类逻辑输出到底部文本区域。
    if (menu_) {
      return;
    }

    SetColor(UIElement::LOG);
    int row = text_row_;
    size_t count = 0;
    for (int ty = ScreenHeight() - margin_height_ - char_height_; ty >= y && count < text_rows_;
         ty -= char_height_, ++count) {
      DrawTextLine(margin_width_, ty, text_[row], false);
      --row;
      if (row < 0) row = text_rows_ - 1;
    }
  }

  void draw_battery_capacity_locked() override {
    if (is_battery_less) {
      return;
    }

    std::string batt_capacity = std::to_string(batt_capacity_) + '%';
    if (charging_) {
      batt_capacity.push_back('+');
    } else if (batt_capacity.back() == '+') {
      batt_capacity.pop_back();
    }

    if (!menu_) {
      return;
    }

    const int y = kLogoY + (kLogoHeight - char_height_) / 2;
    int x = (ScreenWidth() - margin_width_ * 2 - kMenuIndent) - char_width_;

    SetColor(UIElement::INFO);

    int icon_x = x + char_width_ / 3;
    int icon_y = y;
    int icon_w = char_width_ / 3;
    int icon_h = std::max(1, char_height_ / 12);
    gr_fill(icon_x, icon_y, icon_x + icon_w, icon_y + icon_h);

    icon_x = x;
    icon_y = y + icon_h;
    icon_w = char_width_;
    icon_h = char_height_ - (char_height_ / 12);
    gr_fill(icon_x, icon_y, icon_x + icon_w, icon_y + icon_h);

    if (batt_capacity_ <= 15) {
      SetColor(UIElement::BATTERY_LOW);
    }
    icon_x = x + char_width_ / 6;
    icon_y = y + char_height_ / 12;
    icon_w = char_width_ - (2 * char_width_ / 6);
    icon_h = char_height_ - (3 * char_height_ / 12);
    int cap_h = icon_h * batt_capacity_ / 100;
    gr_fill(icon_x, icon_y + icon_h - cap_h, icon_x + icon_w, icon_y + icon_h);
    gr_color(0, 0, 0, 255);
    gr_fill(icon_x, icon_y, icon_x + icon_w, icon_y + icon_h - cap_h);

    x -= char_width_;
    SetColor(UIElement::INFO);
    x -= static_cast<int>(batt_capacity.size()) * char_width_;
    DrawTextLine(x, y, batt_capacity.c_str(), false);
  }

 private:
  void DrawHeaderLocked() {
    const bool is_main = menu_->IsMain();

    if (is_main) {
      const GRSurface* logo =
          fastbootd_logo_enabled_ ? fastbootd_logo_.get() : lineage_logo_.get();
      const int logo_x = (ScreenWidth() - kLogoWidth) / 2;
      DrawScaledSurface(logo, kLogoWidth, kLogoHeight, logo_x, kLogoY);
    } else {
      const GRSurface* back =
          (menu_->selection() == -1 && back_icon_sel_) ? back_icon_sel_.get() : back_icon_.get();
      const int icon_w = static_cast<int>(gr_get_width(back));
      const int icon_h = static_cast<int>(gr_get_height(back));
      const int icon_y = (kHeaderHeight - icon_h) / 2;
      if (back != nullptr) {
        DrawSurface(back, 0, 0, icon_w, icon_h, kLogoX, icon_y);
      }
    }

    const size_t title_count = std::min(title_lines_.size(), static_cast<size_t>(kMaxTitleLines));
    if (title_count == 0) {
      return;
    }

    const int line_height = std::max(kTitleLineHeight, menu_char_height_ + 4);
    const int max_chars = (ScreenWidth() - 16) / std::max(1, MenuCharWidth());
    int y = is_main ? kTitleY
                    : (kHeaderHeight - static_cast<int>(title_count) * line_height) / 2;

    SetColor(UIElement::INFO);
    for (size_t i = 0; i < title_count; ++i) {
      std::string line = title_lines_[i];
      if (max_chars > 0 && line.size() > static_cast<size_t>(max_chars)) {
        line.resize(static_cast<size_t>(max_chars));
      }
      const int text_width = static_cast<int>(line.size()) * MenuCharWidth();
      const int title_x = std::max(8, (ScreenWidth() - text_width) / 2);
      gr_text(gr_menu_font(), title_x, y, line.c_str(), false);
      y += line_height;
    }
  }

  mutable TextMenu* text_menu_ = nullptr;
};

}  // namespace

Device* make_device() {
  return new Device(new OrangePiUI());
}
