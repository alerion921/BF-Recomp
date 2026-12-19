#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#pragma comment(lib, "bcrypt.lib")
namespace rex::crypto {
namespace compat_detail {
class Sha256 {
  BCRYPT_ALG_HANDLE alg_{};
  BCRYPT_HASH_HANDLE hash_{};
public:
  Sha256() {
    if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
      BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0);
  }
  Sha256(const Sha256&) = delete;
  ~Sha256() { if (hash_) BCryptDestroyHash(hash_); if (alg_) BCryptCloseAlgorithmProvider(alg_, 0); }
  bool Update(std::string_view data) {
    if (!hash_) return false;
    while (!data.empty()) {
      const auto n = static_cast<ULONG>(data.size() > 1048576 ? 1048576 : data.size());
      if (BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), n, 0) < 0) return false;
      data.remove_prefix(n);
    }
    return true;
  }
  std::string Finish() {
    std::array<unsigned char, 32> digest{};
    if (!hash_ || BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for (auto b : digest) { out += hex[b >> 4]; out += hex[b & 15]; }
    return out;
  }
};
}
inline std::string sha256(std::string_view data) {
  compat_detail::Sha256 hash;
  return hash.Update(data) ? hash.Finish() : std::string{};
}
inline std::string sha256_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  compat_detail::Sha256 hash;
  std::array<char, 65536> buffer{};
  while (in.read(buffer.data(), buffer.size()) || in.gcount()) {
    if (!hash.Update({buffer.data(), static_cast<size_t>(in.gcount())})) return {};
  }
  if (in.bad() || !in.eof()) return {};
  return hash.Finish();
}
}
