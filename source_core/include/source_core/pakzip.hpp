#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <zlib.h>

namespace source_core {

// Minimal, zero-dependency (zlib-backed) ZIP archive reader & store-only writer
// for Source Engine BSP LUMP_PAKFILE (lump 40). Valve Source Engine requires
// uncompressed (method 0 / STORE) entries inside LUMP_PAKFILE for mmap streaming.
class PakZipArchive {
 public:
  struct Entry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    std::vector<uint8_t> raw_data;  // compressed or stored payload
  };

  static std::string normalize_name(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
  }

  bool load_from_memory(const std::vector<uint8_t> &buf) {
    entries_.clear();
    order_.clear();
    if (buf.size() < 22) return false;

    // Locate End of Central Directory (EOCD) signature 0x06054b50
    size_t max_back = std::min<size_t>(buf.size(), 65557);
    size_t eocd_pos = std::string::npos;
    for (size_t back = 22; back <= max_back; ++back) {
      size_t pos = buf.size() - back;
      if (buf[pos] == 0x50 && buf[pos + 1] == 0x4b && buf[pos + 2] == 0x05 && buf[pos + 3] == 0x06) {
        eocd_pos = pos;
        break;
      }
    }
    if (eocd_pos == std::string::npos) return false;

    auto rd16 = [&](size_t off) -> uint16_t {
      uint16_t v = 0;
      std::memcpy(&v, buf.data() + off, 2);
      return v;
    };
    auto rd32 = [&](size_t off) -> uint32_t {
      uint32_t v = 0;
      std::memcpy(&v, buf.data() + off, 4);
      return v;
    };

    uint16_t num_entries = rd16(eocd_pos + 10);
    uint32_t cd_offset = rd32(eocd_pos + 16);
    size_t pos = cd_offset;
    for (uint16_t i = 0; i < num_entries; ++i) {
      if (pos + 46 > buf.size()) break;
      if (rd32(pos) != 0x02014b50u) break;
      uint16_t method = rd16(pos + 10);
      uint32_t crc = rd32(pos + 16);
      uint32_t csize = rd32(pos + 20);
      uint32_t usize = rd32(pos + 24);
      uint16_t nlen = rd16(pos + 28);
      uint16_t xlen = rd16(pos + 30);
      uint16_t clen = rd16(pos + 32);
      uint32_t lh_off = rd32(pos + 42);
      if (pos + 46 + nlen > buf.size()) break;
      std::string fname(reinterpret_cast<const char *>(buf.data() + pos + 46), nlen);
      pos += 46 + nlen + xlen + clen;

      if (lh_off + 30 > buf.size() || rd32(lh_off) != 0x04034b50u) continue;
      uint16_t lh_nlen = rd16(lh_off + 26);
      uint16_t lh_xlen = rd16(lh_off + 28);
      size_t data_off = static_cast<size_t>(lh_off) + 30 + lh_nlen + lh_xlen;
      if (data_off + csize > buf.size()) continue;

      Entry e;
      e.name = fname;
      e.method = method;
      e.crc32 = crc;
      e.comp_size = csize;
      e.uncomp_size = usize;
      e.raw_data.assign(buf.begin() + static_cast<std::ptrdiff_t>(data_off),
                        buf.begin() + static_cast<std::ptrdiff_t>(data_off + csize));
      std::string key = normalize_name(fname);
      if (entries_.find(key) == entries_.end()) {
        order_.push_back(key);
      }
      entries_[key] = std::move(e);
    }
    return true;
  }

  bool read_file(const std::string &rel_path, std::vector<uint8_t> &out) const {
    auto it = entries_.find(normalize_name(rel_path));
    if (it == entries_.end()) return false;
    const Entry &e = it->second;
    if (e.method == 0) {
      out = e.raw_data;
      return true;
    }
    if (e.method == 8) {
      out.resize(e.uncomp_size);
      z_stream zs{};
      if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
      zs.next_in = const_cast<Bytef *>(e.raw_data.data());
      zs.avail_in = static_cast<uInt>(e.raw_data.size());
      zs.next_out = out.data();
      zs.avail_out = static_cast<uInt>(out.size());
      int ret = inflate(&zs, Z_FINISH);
      inflateEnd(&zs);
      return (ret == Z_STREAM_END || ret == Z_OK);
    }
    return false;
  }

  void put_stored_file(const std::string &name, std::vector<uint8_t> data) {
    std::string key = normalize_name(name);
    Entry e;
    e.name = name;
    e.method = 0;  // STORE (Valve BSP PAK requirement)
    e.crc32 = static_cast<uint32_t>(
        ::crc32(0L, data.empty() ? Z_NULL : data.data(), static_cast<uInt>(data.size())));
    e.comp_size = static_cast<uint32_t>(data.size());
    e.uncomp_size = static_cast<uint32_t>(data.size());
    e.raw_data = std::move(data);
    if (entries_.find(key) == entries_.end()) {
      order_.push_back(key);
    }
    entries_[key] = std::move(e);
  }

  std::vector<uint8_t> serialize() const {
    std::vector<uint8_t> out;
    auto push16 = [&](uint16_t v) {
      out.push_back(static_cast<uint8_t>(v & 0xFF));
      out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto push32 = [&](uint32_t v) {
      out.push_back(static_cast<uint8_t>(v & 0xFF));
      out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
      out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
      out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };

    std::vector<std::pair<const Entry *, uint32_t>> offsets;
    offsets.reserve(order_.size());
    for (const auto &key : order_) {
      auto it = entries_.find(key);
      if (it == entries_.end()) continue;
      const Entry &e = it->second;
      uint32_t lhofs = static_cast<uint32_t>(out.size());
      offsets.emplace_back(&e, lhofs);

      // Local File Header (30 bytes + name + data)
      push32(0x04034b50u);
      push16(20);  // version needed
      push16(0);   // flags
      push16(e.method);
      push16(0);  // mod time
      push16(0);  // mod date
      push32(e.crc32);
      push32(e.comp_size);
      push32(e.uncomp_size);
      push16(static_cast<uint16_t>(e.name.size()));
      push16(0);  // extra len
      out.insert(out.end(), e.name.begin(), e.name.end());
      out.insert(out.end(), e.raw_data.begin(), e.raw_data.end());
    }

    uint32_t cd_start = static_cast<uint32_t>(out.size());
    for (const auto &[ep, lhofs] : offsets) {
      const Entry &e = *ep;
      // Central Directory Header (46 bytes + name)
      push32(0x02014b50u);
      push16(20);  // version made by
      push16(20);  // version needed
      push16(0);   // flags
      push16(e.method);
      push16(0);
      push16(0);
      push32(e.crc32);
      push32(e.comp_size);
      push32(e.uncomp_size);
      push16(static_cast<uint16_t>(e.name.size()));
      push16(0);
      push16(0);
      push16(0);
      push16(0);
      push32(0);
      push32(lhofs);
      out.insert(out.end(), e.name.begin(), e.name.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_start;

    // End of Central Directory (22 bytes)
    push32(0x06054b50u);
    push16(0);
    push16(0);
    push16(static_cast<uint16_t>(offsets.size()));
    push16(static_cast<uint16_t>(offsets.size()));
    push32(cd_size);
    push32(cd_start);
    push16(0);
    return out;
  }

  size_t size() const { return entries_.size(); }

 private:
  std::unordered_map<std::string, Entry> entries_;
  std::vector<std::string> order_;
};

}  // namespace source_core
