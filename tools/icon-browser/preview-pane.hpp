// Launcher (Icon Browser) - tools/icon-browser/preview-pane.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#ifdef __INTELLISENSE__
#include <array>
#include <cstddef>
#include <optional>
#endif

#include "bitmap.hpp"

namespace launcher::browser {

class PreviewPane final {
public:
    explicit PreviewPane(Catalog& catalog) : catalog_(catalog) {}

    HWND create(HWND parent, int id);
    void set_appearance(UINT dpi, HFONT font);
    // Returns whether the selected icon can be rendered for the inspector.
    bool set_icon(const IconRecord* record, const IconInspection& inspection);
    [[nodiscard]] int two_row_height(int outer_width) const;

private:
    static constexpr std::array<std::array<int, 4>, 5> sizes_{{
        {16, 24, 32, 48}, {64, 96}, {128}, {256}, {512}
    }};

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT dispatch(UINT message, WPARAM wparam, LPARAM lparam);
    void update_scrollbars();
    void scroll(int bar, unsigned command, int distance = 0);
    void paint();
    void draw(HDC dc, const RECT& dirty);
    HBITMAP bitmap(std::size_t row, std::size_t column);
    int scaled(int value) const;
    int cell_width(int pixels) const;
    int row_width(std::size_t row) const;
    int row_height(std::size_t row) const;
    int content_width() const;
    int content_height() const;

    Catalog& catalog_;
    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    UINT dpi_ = 96;
    std::size_t row_count_ = 0;
    unsigned largest_raster_pixels_ = 0;
    std::optional<IconRecord> icon_;
    std::array<std::array<std::optional<Bitmap>, 4>, sizes_.size()> images_;
    bool updating_scrollbars_ = false;
};

} // namespace launcher::browser
