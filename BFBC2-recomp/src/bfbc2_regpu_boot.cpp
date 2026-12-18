#include "bfbc2_regpu_boot.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <string>

namespace bfbc2 {
// Called on the graphics thread before ReGPU has a game frame to hold.
// BootPresent consumes a top-down 1280 x 720 RGBA image at every resolution.
bool DrawReGpuBootScreen(const wchar_t* stage, uint32_t done, uint32_t total,
                         std::vector<uint8_t>& rgba) {
  constexpr int width = 1280, height = 720;
  HDC dc = CreateCompatibleDC(nullptr);
  if (!dc) return false;
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap) {
    DeleteDC(dc);
    return false;
  }
  HGDIOBJ previous = SelectObject(dc, bitmap);
  auto bar = [&](int x, int y, int w, int h, COLORREF color) {
    RECT r{x,y,x+w,y+h};
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
  };
  auto text = [&](int x, int y, int size, int weight, COLORREF color, const std::wstring& label) {
    HFONT font = CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    auto old = SelectObject(dc,font);
    SetTextColor(dc,color);
    TextOutW(dc,x,y,label.data(),static_cast<int>(label.size()));
    SelectObject(dc,old);
    DeleteObject(font);
  };
  SetBkMode(dc,TRANSPARENT);
  const COLORREF amber = RGB(255,163,56), white = RGB(240,244,248);
  bar(0,0,width,height,RGB(12,18,24));
  bar(140,234,4,24,amber);
  text(158,232,19,FW_BOLD,amber,L"BAD COMPANY 2     /     ReGPU");
  text(138,277,44,FW_SEMIBOLD,white,stage);
  bar(140,363,1000,6,RGB(51,66,80));
  if (total) {
    done = std::min(done,total);
    bar(140,363,int(1000ull*done/total),6,amber);
    SetTextAlign(dc,TA_RIGHT);
    text(1140,295,24,FW_SEMIBOLD,white,std::to_wstring(done) + L" / " + std::to_wstring(total));
    SetTextAlign(dc,TA_LEFT);
  } else {
    const int position = int((GetTickCount64()/4)%1700);
    bar(140+(position <= 850 ? position : 1700-position),363,150,6,amber);
  }
  text(140,400,22,FW_NORMAL,RGB(176,191,204),
       L"Preparing graphics before play. A first run across many maps can take a long time.");
  text(140,433,20,FW_NORMAL,RGB(144,161,176),
       L"Completed shaders are cached for future sessions.");
  GdiFlush();
  rgba.resize(width*height*4);
  const auto* src = static_cast<const uint8_t*>(bits);
  for (size_t i = 0; i < rgba.size(); i += 4) {
    rgba[i] = src[i+2];
    rgba[i+1] = src[i+1];
    rgba[i+2] = src[i];
    rgba[i+3] = 255;
  }
  SelectObject(dc,previous);
  DeleteObject(bitmap);
  DeleteDC(dc);
  return true;
}
}
