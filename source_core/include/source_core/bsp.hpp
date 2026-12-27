#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace source_core {

constexpr uint32_t kBspIdent = 0x50534256u;  // "VBSP"
constexpr int32_t kBspVersion = 20;
constexpr size_t kHeaderLumps = 64;

enum BspLumpId : size_t {
  LUMP_ENTITIES = 0,
  LUMP_PLANES = 1,
  LUMP_TEXDATA = 2,
  LUMP_VERTEXES = 3,
  LUMP_VISIBILITY = 4,
  LUMP_NODES = 5,
  LUMP_TEXINFO = 6,
  LUMP_FACES = 7,
  LUMP_LIGHTING = 8,
  LUMP_OCCLUSION = 9,
  LUMP_LEAFS = 10,
  LUMP_FACEIDS = 11,
  LUMP_EDGES = 12,
  LUMP_SURFEDGES = 13,
  LUMP_MODELS = 14,
  LUMP_WORLDLIGHTS = 15,
  LUMP_LEAFFACES = 16,
  LUMP_LEAFBRUSHES = 17,
  LUMP_BRUSHES = 18,
  LUMP_BRUSHSIDES = 19,
  LUMP_AREAS = 20,
  LUMP_AREAPORTALS = 21,
  LUMP_DISPINFO = 26,
  LUMP_ORIGINALFACES = 27,
  LUMP_PHYSDISP = 28,
  LUMP_PHYSCOLLIDE = 29,
  LUMP_VERTNORMALS = 30,
  LUMP_VERTNORMALINDICES = 31,
  LUMP_DISP_VERTS = 33,
  LUMP_GAME_LUMP = 35,
  LUMP_LEAFWATERDATA = 36,
  LUMP_PAKFILE = 40,
  LUMP_CLIPPORTALVERTS = 41,
  LUMP_CUBEMAPS = 42,
  LUMP_TEXDATA_STRING_DATA = 43,
  LUMP_TEXDATA_STRING_TABLE = 44,
  LUMP_OVERLAYS = 45,
  LUMP_LEAFMINDISTTOWATER = 47,
  LUMP_DISP_TRIS = 48,
  LUMP_LEAF_AMBIENT_INDEX_HDR = 51,
  LUMP_LEAF_AMBIENT_INDEX = 52,
  LUMP_LIGHTING_HDR = 53,
  LUMP_WORLDLIGHTS_HDR = 54,
  LUMP_LEAF_AMBIENT_LIGHTING_HDR = 55,
  LUMP_LEAF_AMBIENT_LIGHTING = 56,
  LUMP_FACES_HDR = 58,
  LUMP_MAP_FLAGS = 59
};

enum BspEmitType : int32_t {
  EMIT_SURFACE = 0,
  EMIT_POINT = 1,
  EMIT_SPOTLIGHT = 2,
  EMIT_SKYLIGHT = 3,
  EMIT_QUAKELIGHT = 4,
  EMIT_SKYAMBIENT = 5
};

enum BspMapFlags : uint32_t {
  LVLFLAGS_BAKED_STATIC_PROP_LIGHTING_NONHDR = 0x00000001u,
  LVLFLAGS_BAKED_STATIC_PROP_LIGHTING_HDR = 0x00000002u
};

#pragma pack(push, 1)
struct BspLumpDirEntry {
  int32_t fileofs = 0;
  int32_t filelen = 0;
  int32_t version = 0;
  char fourCC[4] = {0, 0, 0, 0};
};

struct BspHeader {
  uint32_t ident = kBspIdent;
  int32_t version = kBspVersion;
  BspLumpDirEntry lumps[kHeaderLumps]{};
  int32_t mapRevision = 1;
};

struct BspPlane {
  float normal[3] = {0, 0, 1};
  float dist = 0;
  int32_t type = 0;
};

struct BspVertex {
  float point[3] = {0, 0, 0};
};

struct BspEdge {
  uint16_t v[2] = {0, 0};
};

struct BspTexInfo {
  float textureVecs[2][4] = {};
  float lightmapVecs[2][4] = {};
  int32_t flags = 0;
  int32_t texdata = 0;
};

struct BspTexData {
  float reflectivity[3] = {0.5f, 0.5f, 0.5f};
  int32_t nameStringTableID = 0;
  int32_t width = 512;
  int32_t height = 512;
  int32_t view_width = 512;
  int32_t view_height = 512;
};

struct BspFace {
  uint16_t planenum = 0;
  uint8_t side = 0;
  uint8_t onNode = 0;
  int32_t firstedge = 0;
  int16_t numedges = 0;
  int16_t texinfo = 0;
  int16_t dispinfo = -1;
  int16_t surfaceFogVolumeID = 0;
  uint8_t styles[4] = {0, 255, 255, 255};
  int32_t lightofs = -1;
  float area = 0.0f;
  int32_t lightmapTextureMinsInLuxels[2] = {0, 0};
  int32_t lightmapTextureSizeInLuxels[2] = {4, 4};
  int32_t origFace = -1;
  uint16_t numPrims = 0;
  uint16_t firstPrimID = 0;
  uint32_t smoothingGroups = 0;
};

struct BspNode {
  int32_t planenum = 0;
  int32_t children[2] = {-1, -2};
  int16_t mins[3] = {0, 0, 0};
  int16_t maxs[3] = {0, 0, 0};
  uint16_t firstface = 0;
  uint16_t numfaces = 0;
  int16_t area = 0;
  int16_t padding = 0;
};

struct BspLeaf {
  int32_t contents = 0;
  int16_t cluster = 0;
  int16_t area_flags = 0;
  int16_t mins[3] = {0, 0, 0};
  int16_t maxs[3] = {0, 0, 0};
  uint16_t firstleafface = 0;
  uint16_t numleaffaces = 0;
  uint16_t firstleafbrush = 0;
  uint16_t numleafbrushes = 0;
  int16_t leafWaterDataID = -1;
  int16_t padding = 0;
};

struct BspBrush {
  int32_t firstside = 0;
  int32_t numsides = 0;
  int32_t contents = 1;  // CONTENTS_SOLID
};

struct BspBrushSide {
  uint16_t planenum = 0;
  int16_t texinfo = 0;
  int16_t dispinfo = -1;
  int16_t bevel = 0;
};

struct BspArea {
  int32_t numareaportals = 0;
  int32_t firstareaportal = 0;
};

struct BspAreaPortal {
  uint16_t m_PortalKey = 0;
  uint16_t otherarea = 0;
  uint16_t m_FirstClipPortalVert = 0;
  uint16_t m_nClipPortalVerts = 0;
  int32_t planenum = 0;
};

struct BspModel {
  float mins[3] = {};
  float maxs[3] = {};
  float origin[3] = {};
  int32_t headnode = 0;
  int32_t firstface = 0;
  int32_t numfaces = 0;
};

struct ColorRGBExp32 {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  int8_t exponent = 0;
};

struct BspLeafAmbientIndex {
  uint16_t ambientSampleCount = 1;
  uint16_t firstAmbientSample = 0;
};

struct BspLeafAmbientLighting {
  ColorRGBExp32 cube[6]{};
  uint8_t x = 128;
  uint8_t y = 128;
  uint8_t z = 128;
  uint8_t pad = 0;
};

struct BspGameLumpEntry {
  int32_t id = 0;       // 'sprp' = 0x73707270 (little-endian "prps")
  uint16_t flags = 0;
  uint16_t version = 10;
  int32_t fileofs = 0;  // relative in memory; relocated to absolute file offset on save()
  int32_t filelen = 0;
};

struct BspStaticPropV10 {
  float origin[3] = {0, 0, 0};
  float angles[3] = {0, 0, 0};
  uint16_t propType = 0;
  uint16_t firstLeaf = 0;
  uint16_t leafCount = 0;
  uint8_t solid = 6;
  uint8_t flags = 0;
  int32_t skin = 0;
  float fadeMinDist = -1.0f;
  float fadeMaxDist = 0.0f;
  float lightingOrigin[3] = {0, 0, 0};
  float forcedFadeScale = 1.0f;
  uint8_t minCPULevel = 0;
  uint8_t maxCPULevel = 0;
  uint8_t minGPULevel = 0;
  uint8_t maxGPULevel = 0;
  uint32_t diffuseModulation = 0xFFFFFFFFu;
  uint32_t flagsEx = 0;
};
struct BspDispInfo {
  float startPosition[3] = {0, 0, 0};
  int32_t DispVertStart = 0;
  int32_t DispTriStart = 0;
  int32_t power = 2;
  int32_t minTess = 0;
  float smoothingAngle = 0.0f;
  int32_t contents = 1;
  uint16_t MapFace = 0;
  int32_t LightmapAlphaStart = 0;
  int32_t LightmapSamplePositionStart = 0;
  uint8_t neighbors[90] = {};  // EdgeNeighbors (48B) + CornerNeighbors (42B); initialize edge m_iNeighbor=0xFFFF
  uint32_t AllowedVerts[10] = {
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
  };
};

struct BspDispVert {
  float vec[3] = {0, 0, 1};
  float dist = 0.0f;
  float alpha = 0.0f;
};

struct BspDispTri {
  uint16_t tags = 0x0001;  // DISPTRI_TAG_SURFACE | WALKABLE
};

struct BspCubemapSample {
  int32_t origin[3] = {0, 0, 0};
  int32_t size = 0;
};

struct BspOverlay {
  int32_t Id = 0;
  int16_t TexInfo = 0;
  uint16_t FaceCountAndRenderOrder = 0;
  int32_t Ofaces[64] = {};
  float U[2] = {0.0f, 1.0f};
  float V[2] = {0.0f, 1.0f};
  float UVPoints[4][3] = {};
  float Origin[3] = {0, 0, 0};
  float BasisNormal[3] = {0, 0, 1};
};

struct BspWorldLight {
  float origin[3] = {0, 0, 0};
  float intensity[3] = {0, 0, 0};
  float normal[3] = {0, 0, 1};
  int32_t cluster = 0;
  int32_t type = EMIT_POINT;
  int32_t style = 0;
  float stopdot = 0.0f;
  float stopdot2 = 0.0f;
  float exponent = 0.0f;
  float radius = 0.0f;
  float constant_attn = 0.0f;
  float linear_attn = 0.0f;
  float quadratic_attn = 1.0f;
  int32_t flags = 0;
  int32_t texinfo = 0;
  int32_t owner = 0;
};

struct BspLeafWaterData {
  float surfaceZ = 0.0f;
  float minZ = 0.0f;
  int16_t surfaceTexInfoID = 0;
  int16_t pad = 0;
};

struct BspOccluderData {
  int32_t flags = 0;
  int32_t firstpoly = 0;
  int32_t polycount = 0;
  float mins[3] = {0, 0, 0};
  float maxs[3] = {0, 0, 0};
  int32_t area = 1;
};

struct BspOccluderPolyData {
  int32_t firstvertexindex = 0;
  int32_t vertexcount = 0;
  int32_t planenum = 0;
};
#pragma pack(pop)
static_assert(sizeof(BspGameLumpEntry) == 16, "BspGameLumpEntry must be 16 bytes");
static_assert(sizeof(BspStaticPropV10) == 72, "BspStaticPropV10 must be 72 bytes");
static_assert(sizeof(BspDispInfo) == 176, "BspDispInfo must be 176 bytes");
static_assert(sizeof(BspDispVert) == 20, "BspDispVert must be 20 bytes");
static_assert(sizeof(BspDispTri) == 2, "BspDispTri must be 2 bytes");
static_assert(sizeof(BspCubemapSample) == 16, "BspCubemapSample must be 16 bytes");
static_assert(sizeof(BspOverlay) == 352, "BspOverlay must be 352 bytes");
static_assert(sizeof(BspWorldLight) == 88, "BspWorldLight must be 88 bytes");
static_assert(sizeof(BspLeafWaterData) == 12, "BspLeafWaterData must be 12 bytes");
static_assert(sizeof(BspOccluderData) == 40, "BspOccluderData must be 40 bytes");
static_assert(sizeof(BspOccluderPolyData) == 12, "BspOccluderPolyData must be 12 bytes");

struct BspFile {
  int32_t version = kBspVersion;
  int32_t map_revision = 1;
  std::array<std::vector<uint8_t>, kHeaderLumps> lumps;

  template <typename T>
  void set_lump_vec(BspLumpId id, const std::vector<T> &vec) {
    auto &dst = lumps[id];
    dst.resize(vec.size() * sizeof(T));
    if (!vec.empty()) {
      std::memcpy(dst.data(), vec.data(), dst.size());
    }
  }

  template <typename T>
  std::vector<T> get_lump_vec(BspLumpId id) const {
    const auto &src = lumps[id];
    size_t count = src.size() / sizeof(T);
    std::vector<T> out(count);
    if (count > 0) {
      std::memcpy(out.data(), src.data(), count * sizeof(T));
    }
    return out;
  }

  bool load(const std::string &path, std::string *err = nullptr);
  bool save(const std::string &path, std::string *err = nullptr) const;
};

}  // namespace source_core
