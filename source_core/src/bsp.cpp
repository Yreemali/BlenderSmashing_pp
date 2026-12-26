#include "source_core/bsp.hpp"

#include <cstring>
#include <fstream>

namespace source_core {

bool BspFile::load(const std::string &path, std::string *err) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) {
    if (err) *err = "Cannot open BSP file: " + path;
    return false;
  }
  BspHeader hdr{};
  ifs.read(reinterpret_cast<char *>(&hdr), sizeof(hdr));
  if (!ifs || hdr.ident != kBspIdent) {
    if (err) *err = "Invalid BSP header (expected VBSP)";
    return false;
  }
  version = hdr.version;
  map_revision = hdr.mapRevision;

  for (size_t i = 0; i < kHeaderLumps; ++i) {
    lumps[i].clear();
    if (hdr.lumps[i].filelen > 0 && hdr.lumps[i].fileofs > 0) {
      lumps[i].resize(static_cast<size_t>(hdr.lumps[i].filelen));
      ifs.seekg(hdr.lumps[i].fileofs);
      ifs.read(reinterpret_cast<char *>(lumps[i].data()), hdr.lumps[i].filelen);
      // Convert LUMP_GAME_LUMP absolute file offsets to lump-relative in memory
      if (i == LUMP_GAME_LUMP && lumps[i].size() >= sizeof(int32_t)) {
        int32_t cnt = 0;
        std::memcpy(&cnt, lumps[i].data(), sizeof(int32_t));
        for (int32_t k = 0; k < cnt; ++k) {
          size_t off = sizeof(int32_t) + static_cast<size_t>(k) * sizeof(BspGameLumpEntry);
          if (off + sizeof(BspGameLumpEntry) <= lumps[i].size()) {
            BspGameLumpEntry e{};
            std::memcpy(&e, lumps[i].data() + off, sizeof(e));
            e.fileofs -= hdr.lumps[i].fileofs;
            std::memcpy(lumps[i].data() + off, &e, sizeof(e));
          }
        }
      }
    }
  }
  return true;
}

bool BspFile::save(const std::string &path, std::string *err) const {
  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  if (!ofs) {
    if (err) *err = "Cannot write BSP file: " + path;
    return false;
  }
  BspHeader hdr{};
  hdr.ident = kBspIdent;
  hdr.version = version;
  hdr.mapRevision = map_revision;

  int32_t offset = static_cast<int32_t>(sizeof(BspHeader));
  for (size_t i = 0; i < kHeaderLumps; ++i) {
    if (!lumps[i].empty()) {
      // 4-byte alignment per Valve VBSP spec
      offset = (offset + 3) & ~3;
      hdr.lumps[i].fileofs = offset;
      hdr.lumps[i].filelen = static_cast<int32_t>(lumps[i].size());
      // Source BSP v20 lump versions matching Garry's Mod / Source 2009
      if (i == LUMP_OCCLUSION) {
        hdr.lumps[i].version = 2;
      } else if (i == LUMP_LEAFS || i == LUMP_FACES || i == LUMP_FACES_HDR ||
                 i == LUMP_LIGHTING || i == LUMP_LIGHTING_HDR ||
                 i == LUMP_LEAF_AMBIENT_LIGHTING || i == LUMP_LEAF_AMBIENT_LIGHTING_HDR) {
        hdr.lumps[i].version = 1;
      } else {
        hdr.lumps[i].version = 0;
      }
      offset += hdr.lumps[i].filelen;
    }
  }

  ofs.write(reinterpret_cast<const char *>(&hdr), sizeof(hdr));
  for (size_t i = 0; i < kHeaderLumps; ++i) {
    if (!lumps[i].empty()) {
      auto cur = static_cast<int32_t>(ofs.tellp());
      while (cur < hdr.lumps[i].fileofs) {
        char zero = 0;
        ofs.write(&zero, 1);
        ++cur;
      }
      if (i == LUMP_GAME_LUMP && lumps[i].size() >= sizeof(int32_t)) {
        // Relocate lump-relative LUMP_GAME_LUMP offsets to exact absolute file offsets on disk!
        std::vector<uint8_t> gl = lumps[i];
        int32_t cnt = 0;
        std::memcpy(&cnt, gl.data(), sizeof(int32_t));
        for (int32_t k = 0; k < cnt; ++k) {
          size_t off = sizeof(int32_t) + static_cast<size_t>(k) * sizeof(BspGameLumpEntry);
          if (off + sizeof(BspGameLumpEntry) <= gl.size()) {
            BspGameLumpEntry e{};
            std::memcpy(&e, gl.data() + off, sizeof(e));
            e.fileofs += hdr.lumps[i].fileofs;
            std::memcpy(gl.data() + off, &e, sizeof(e));
          }
        }
        ofs.write(reinterpret_cast<const char *>(gl.data()), static_cast<std::streamsize>(gl.size()));
      } else {
        ofs.write(reinterpret_cast<const char *>(lumps[i].data()),
                  static_cast<std::streamsize>(lumps[i].size()));
      }
    }
  }
  return static_cast<bool>(ofs);
}

}  // namespace source_core
