#pragma once

#include <algorithm>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bfbc2 {

inline std::string JsonQuote(std::string_view text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<unsigned char>(c) >= 0x20) out += c;
  }
  return out + "\"";
}

// Just enough JSON for one answer, and the way in which the site's page writes the same data for its scripts: names without
// quotes, !0 and !1 for true and false, $R[12]= before each value.
struct Json {
  enum Kind { kNull, kBool, kNumber, kText, kArray, kObject } kind = kNull;
  double number = 0;
  std::string text;
  std::vector<Json> items;
  std::vector<std::pair<std::string, Json>> fields;

  const Json& operator[](std::string_view name) const {
    static const Json none;
    for (const auto& [key, value] : fields) {
      if (key == name) return value;
    }
    return none;
  }
  int Int(int fallback = 0) const { return kind == kNumber && number > -2e9 && number < 2e9 ? int(number) : fallback; }
  bool True(bool fallback) const { return kind == kBool ? number != 0 : fallback; }
};

struct JsonReader {
  std::string_view in;
  size_t at = 0;
  bool bad = false;
  bool plain = true;  // a text's new lines become spaces, and what is not ASCII a '?'

  char Next() {
    while (at < in.size() && (in[at] == ' ' || in[at] == '\n' || in[at] == '\r' || in[at] == '\t')) ++at;
    return at < in.size() ? in[at] : '\0';
  }
  bool Take(char c) {
    if (Next() != c) return false;
    ++at;
    return true;
  }
  std::string Text() {
    std::string out;
    if (!Take('"')) bad = true;
    while (!bad && at < in.size() && in[at] != '"') {
      char c = in[at++];
      if (c == '\\' && at < in.size()) {
        c = in[at++];
        if (c == 'u') {
          const long code = std::strtol(std::string(in.substr(at, 4)).c_str(), nullptr, 16);
          at = std::min(in.size(), at + 4);
          if (!plain && code >= 0xA0 && code < 0x800) {
            out += char(0xC0 | code >> 6);
            c = char(0x80 | (code & 0x3F));
          } else {
            c = code >= 32 && code < 127 ? char(code) : '?';
          }
        } else if (c == 'n' && !plain) {
          c = '\n';
        } else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f') {
          c = ' ';
        }
      }
      out += c;
    }
    if (at >= in.size()) bad = true;
    ++at;
    return out;
  }
  Json Read(int depth = 0) {
    Json v;
    char c = Next();
    if (in.substr(at).starts_with("$R[")) {
      at = std::min(in.find(']', at), in.size() - 1) + 1;
      if (!Take('=')) return v;  // a value from before
      c = Next();
    }
    if (depth > 24 || !c) {
      bad = true;
    } else if (c == '"') {
      v.kind = Json::kText;
      v.text = Text();
    } else if (c == '[') {
      v.kind = Json::kArray;
      ++at;
      if (Take(']')) return v;
      do v.items.push_back(Read(depth + 1));
      while (!bad && Take(','));
      if (!Take(']')) bad = true;
    } else if (c == '{') {
      v.kind = Json::kObject;
      ++at;
      if (Take('}')) return v;
      do {
        std::string key;
        if (Next() == '"') {
          key = Text();
        } else {
          const size_t end = std::min(in.find_first_of(":,}", at), in.size());
          key = in.substr(at, end - at);
          at = end;
        }
        if (!Take(':')) bad = true;
        if (bad) return v;
        v.fields.emplace_back(std::move(key), Read(depth + 1));
      } while (!bad && Take(','));
      if (!Take('}')) bad = true;
    } else {
      const size_t end = std::min(in.find_first_of(",]} \n\r\t", at), in.size());
      const std::string word(in.substr(at, end - at));
      at = end;
      if (word == "true" || word == "false" || word == "!0" || word == "!1") {
        v.kind = Json::kBool;
        v.number = word == "true" || word == "!0";
      } else if (word != "null" && !word.starts_with("void")) {
        char* stop = nullptr;
        v.number = std::strtod(word.c_str(), &stop);
        v.kind = Json::kNumber;
        if (word.empty() || *stop) bad = true;
      }
    }
    return v;
  }
};

}  // namespace bfbc2
