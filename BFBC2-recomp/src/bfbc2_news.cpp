#include "bfbc2_news.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include <rex/logging.h>

#include "bfbc2_json.h"
#include "bfbc2_online.h"
#include "bfbc2_ui_bridge.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace bfbc2 {
namespace {

constexpr const char* kPage = "https://github.com/alerion921/BF-Recomp";
constexpr const char* kApi = "https://api.github.com/repos/alerion921/BF-Recomp";

constexpr float kHead = 40, kPad = 16, kTitle = 17, kText = 14.5f, kTitleLine = 20, kLine = 17;

void OpenLink(const std::string& link) {
  if (!link.starts_with(kPage)) return;
#ifdef _WIN32
  ShellExecuteW(nullptr, L"open", std::wstring(link.begin(), link.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

Json Get(const std::string& path) {
  std::string body;
  if (!HttpGet(kApi + path, body, 8000, 1u << 20)) return {};
  JsonReader reader{body};
  reader.plain = false;
  Json answer = reader.Read();
  return reader.bad ? Json{} : answer;
}

std::string Trimmed(std::string text) {
  while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\r')) text.pop_back();
  const size_t from = text.find_first_not_of(" \n\r");
  return from == std::string::npos ? std::string() : text.substr(from);
}

// A commit's message: its first line is the name; without the lines that programs add at the end.
void Split(const std::string& message, News::Note& note) {
  const size_t end = message.find('\n');
  note.title = Trimmed(message.substr(0, end));
  size_t at = end == std::string::npos ? message.size() : end + 1;
  while (at < message.size()) {
    const size_t next = std::min(message.find('\n', at), message.size());
    const std::string line = Trimmed(message.substr(at, next - at));
    at = next + 1;
    if (line.starts_with("Co-authored-by:") || line.starts_with("Co-Authored-By:") || line.starts_with("Signed-off-by:")) continue;
    if (line.empty() && note.text.ends_with("\n")) continue;
    note.text += line + '\n';
  }
  note.text = Trimmed(note.text);
}

// 2026-12-22T11:31:15Z
std::string Day(const std::string& date) {
  constexpr const char* kMonths[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  if (date.size() < 10) return {};
  const int month = std::atoi(date.substr(5, 2).c_str()), day = std::atoi(date.substr(8, 2).c_str());
  if (month < 1 || month > 12) return {};
  return std::to_string(day) + " " + kMonths[month - 1];
}

// The text in lines of this width; more than `most`: the last one ends in dots.
std::vector<std::string> Lines(const Stage& s, const std::string& text, float size, float width, size_t most) {
  std::vector<std::string> lines;
  ImFont* font = Stage::Font(false);
  const char *at = text.c_str(), *end = at + text.size();
  while (at < end && lines.size() < most) {
    const char* line = std::find(at, end, '\n');
    const char* stop = font->CalcWordWrapPosition(size * s.scale, at, line, width * s.scale);
    if (stop == at) ++stop;
    lines.emplace_back(at, stop);
    at = stop;
    while (at < line && *at == ' ') ++at;
    if (at == line && at < end) ++at;
  }
  if (at < end && !lines.empty()) {
    std::string& last = lines.back();
    while (!last.empty() && (last.back() == '.' || last.back() == ' ' || s.Width(last + "...", size) > width)) last.pop_back();
    last += "...";
  }
  return lines;
}

}  // namespace

News::Shared& News::There() {
  static Shared* const shared = new Shared;  // the worker may outlive the menu
  return *shared;
}

void News::Start() {
  State none = State::kNone;
  if (There().state.compare_exchange_strong(none, State::kAsking)) std::thread(Ask).detach();
}

void News::Ask() {
  struct Commit {
    Note note;
    std::string date;
  };
  std::vector<Commit> commits;
  // The latest work can be on any branch.
  const Json branches = Get("/branches?per_page=8");
  for (const Json& branch : branches.items) {
    const Json list = Get("/commits?per_page=" + std::to_string(kMost) + "&sha=" + branch["name"].text);
    for (const Json& item : list.items) {
      Commit commit;
      commit.note.link = item["html_url"].text;
      commit.date = item["commit"]["committer"]["date"].text;
      if (commit.note.link.empty() ||
          std::ranges::any_of(commits, [&](const Commit& c) { return c.note.link == commit.note.link; })) {
        continue;
      }
      Split(item["commit"]["message"].text, commit.note);
      commit.note.day = Day(commit.date);
      commits.push_back(std::move(commit));
    }
  }
  std::ranges::stable_sort(commits, [](const Commit& a, const Commit& b) { return a.date > b.date; });
  if (commits.size() > kMost) commits.resize(kMost);
  if (commits.empty()) REXLOG_WARN("[News] GitHub did not give the project's latest commits");
  Shared& shared = There();
  {
    std::lock_guard lock(shared.mutex);
    for (Commit& commit : commits) shared.notes.push_back(std::move(commit.note));
  }
  shared.state = commits.empty() ? State::kFailed : State::kThere;
}

// Every note has up to three lines for its name and as much of its text as there is room for: the same for all.
void News::Lay(const Stage& s, float inner, float room) {
  const ImFont* font = Stage::Font(false);
  if (!shown_.empty() && laid_scale_ == s.scale && laid_room_ == room && laid_font_ == font) return;
  laid_scale_ = s.scale;
  laid_room_ = room;
  laid_font_ = font;
  for (size_t most = 7; most-- > 0;) {
    shown_.clear();
    all_ = kHead + 4;
    for (const Note& note : notes_) {
      Shown n;
      n.title = Lines(s, note.title, kTitle, inner - 62, most > 1 ? 3 : most + 1);
      if (most) n.text = Lines(s, note.text, kText, inner, most);
      n.h = 14 + kTitleLine * float(n.title.size()) + (n.text.empty() ? 0 : 2 + kLine * float(n.text.size()));
      all_ += n.h;
      shown_.push_back(std::move(n));
    }
    if (all_ <= room) return;
  }
}

void News::Draw(const Stage& s, float x, float top, float w, float bottom, float mx, float my, bool click) {
  const State state = There().state;
  if (notes_.empty() && state == State::kThere) {
    std::lock_guard lock(There().mutex);
    notes_ = There().notes;
  }
  const look::Ink ink = look::InkOf(s);
  const float inner = w - 2 * kPad;
  const auto over = [&](float y, float h) { return mx >= x && mx < x + w && my >= y && my < y + h; };
  const auto head = [&](float h) {
    s.Box(x, top, w, h, s.Color(10, 10, 10, 214));
    s.Box(x, top, w, 3, ink.orange);
    s.Write(x + kPad, top + 12, "PATCH NOTES", 19, ink.orange);
    const std::string page = "GITHUB";
    const float pw = s.Width(page, 14) + 20, px = x + w - pw;
    const bool on = mx >= px && mx < x + w && my >= top && my < top + kHead;
    s.Write(px + 4, top + 15, page, 14, on ? ink.orange : ink.grey);
    if (on && click) {
      GetUiBridge().sound = kSoundSelect;
      OpenLink(kPage);
    }
  };
  if (notes_.empty()) {
    head(kHead + 34);
    s.Write(x + kPad, top + kHead + 4, state == State::kFailed ? "GitHub cannot be reached now." : "Asking GitHub...", 15, ink.grey);
    return;
  }
  Lay(s, inner, bottom - top);
  head(all_);
  float y = top + kHead;
  for (size_t i = 0; i < shown_.size(); ++i) {
    const Shown& n = shown_[i];
    const Note& note = notes_[i];
    if (y + n.h > bottom + 1) break;
    const bool on = over(y, n.h);
    if (on) {
      s.Box(x, y, w, n.h, s.Color(255, 255, 255, 22));
      s.Box(x, y, 3, n.h, ink.orange);
    } else if (i) {
      s.Box(x + kPad, y, inner, 1, s.Color(255, 255, 255, 28));
    }
    float at = y + 6;
    for (const std::string& line : n.title) {
      s.Write(x + kPad, at, line, kTitle, on ? ink.orange : ink.white);
      at += kTitleLine;
    }
    s.Write(x + w - kPad - s.Width(note.day, 13), y + 9, note.day, 13, ink.grey);
    if (!n.text.empty()) at += 2;
    for (const std::string& line : n.text) {
      s.Write(x + kPad, at, line, kText, ink.grey);
      at += kLine;
    }
    if (on && click) {
      GetUiBridge().sound = kSoundSelect;
      OpenLink(note.link);
    }
    y += n.h;
  }
}

}  // namespace bfbc2
