// Sleeping_Dogs-nx: Full multi-threaded PMCQ (UFG::qDecompressLZ) & raw Xenos (0x102A11xx) shader scanner.
// Scans Base .big, TU1 PATCH1.BIG, all 26 DLC .big, *.perm.bin, out/renut_image.bin, and base_image.bin.
// Deduplicates containers using XXH3_64bits matching tools/renut_shader_dump.py (<out>/{vs,ps}_<xxh3_64>.bin).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "xxhash.h"

namespace fs = std::filesystem;

namespace {

inline uint32_t RdBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline uint16_t RdLE16(const uint8_t* p) {
  return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}
inline uint32_t RdLE32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint64_t RdLE64(const uint8_t* p) {
  return uint64_t(RdLE32(p)) | (uint64_t(RdLE32(p + 4)) << 32);
}

struct Stats {
  std::atomic<uint64_t> files_scanned{0};
  std::atomic<uint64_t> bytes_scanned{0};
  std::atomic<uint64_t> chunks_ok{0};
  std::atomic<uint64_t> chunks_fail{0};
  std::atomic<uint64_t> source_stfs_corrupt{0};
  std::atomic<uint64_t> other_pmcq{0};
  std::atomic<uint64_t> vs_hits{0};
  std::atomic<uint64_t> ps_hits{0};
};

// Exact port of UFG::qDecompressLZ returning decompressed size written (<= usize).
bool DecompressPMCQ(const uint8_t* comp, size_t comp_len, uint8_t* out, size_t usize, size_t& out_di) {
  uint32_t mrf[32] = {};
  uint32_t mrf_idx = 0;
  size_t si = 0;
  size_t di = 0;
  while (si < comp_len) {
    const uint8_t op = comp[si++];
    if (op < 32) {
      const size_t ln = size_t(op) + 1;
      if (si + ln > comp_len || di + ln > usize) return false;
      std::memcpy(out + di, comp + si, ln);
      si += ln;
      di += ln;
    } else {
      const uint32_t top3 = (op >> 5) & 7u;
      size_t ln = 0;
      size_t dist = 0;
      if (top3 == 1) {
        const uint32_t ent = mrf[op & 0x1Fu];
        ln = ent >> 16;
        dist = ent & 0xFFFFu;
      } else {
        if (si >= comp_len) return false;
        const uint8_t b1 = comp[si++];
        dist = (size_t(op & 0x1Fu) << 8) | size_t(b1);
        if (top3 == 7) {
          if (si >= comp_len) return false;
          ln = size_t(comp[si++]) + 1;
        } else {
          ln = size_t(top3) + 1;
        }
        mrf[mrf_idx] = (uint32_t(ln) << 16) | uint32_t(dist);
        mrf_idx = (mrf_idx + 1u) & 0x1Fu;
      }
      if (dist == 0 || dist > di || ln == 0 || di + ln > usize) return false;
      size_t src_pos = di - dist;
      for (size_t k = 0; k < ln; ++k) {
        out[di++] = out[src_pos++];
      }
    }
  }
  out_di = di;
  return si == comp_len;
}

struct UniqueStore {
  fs::path out_dir;
  std::mutex mtx;
  std::unordered_map<uint64_t, uint8_t> seen; // hash -> 1=vs, 0=ps (note: prefix differs by kind in filename)
  uint64_t vs_unique = 0;
  uint64_t ps_unique = 0;
  uint64_t zero_ct_count = 0;

  void Add(const uint8_t* blob, size_t len, bool is_vs, bool has_ct) {
    const uint64_t h = XXH3_64bits(blob, len);
    const uint64_t key = h ^ (is_vs ? 0x9e3779b97f4a7c15ULL : 0ULL);
    {
      std::lock_guard<std::mutex> lock(mtx);
      if (!seen.emplace(key, is_vs ? 1 : 0).second) return;
      if (is_vs) ++vs_unique;
      else ++ps_unique;
      if (!has_ct) ++zero_ct_count;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "%s_%016llx.bin", is_vs ? "vs" : "ps",
                  static_cast<unsigned long long>(h));
    const fs::path dst = out_dir / name;
    if (!fs::exists(dst)) {
      FILE* f = nullptr;
      if (_wfopen_s(&f, dst.wstring().c_str(), L"wb") == 0 && f) {
        std::fwrite(blob, 1, len, f);
        std::fclose(f);
      }
    }
  }
};

void ScanBufferForShaders(const uint8_t* data, size_t len, UniqueStore& store, Stats& stats) {
  if (len < 0x24) return;
  size_t i = 0;
  while (i + 0x24 <= len) {
    const uint8_t* hit = static_cast<const uint8_t*>(std::memchr(data + i, 0x10, len - 0x23 - i));
    if (!hit) break;
    const size_t o = size_t(hit - data);
    if (hit[1] == 0x2A && hit[2] == 0x11) {
      const uint32_t virt = RdBE32(hit + 4);
      const uint32_t phys = RdBE32(hit + 8);
      const uint32_t ct = RdBE32(hit + 0x10);
      const uint32_t dt = RdBE32(hit + 0x14);
      const uint32_t so = RdBE32(hit + 0x18);
      if (0x24u <= virt && virt < 0x100000u && phys > 0u && phys < 0x1000000u &&
          o + size_t(virt) + size_t(phys) <= len && ct < virt && dt < virt &&
          0x24u <= so && so + 8u <= virt) {
        const uint32_t poff = RdBE32(hit + so);
        const uint32_t psize = RdBE32(hit + so + 4);
        if (poff + psize == phys) {
          const bool is_vs = (hit[3] & 1u) != 0;
          if (is_vs) stats.vs_hits.fetch_add(1, std::memory_order_relaxed);
          else stats.ps_hits.fetch_add(1, std::memory_order_relaxed);
          store.Add(hit, size_t(virt) + size_t(phys), is_vs, ct != 0);
          i = o + size_t(virt) + size_t(phys);
          continue;
        }
      }
    }
    i = o + 1;
  }
}

void ScanMappedFile(const fs::path& p, UniqueStore& store, Stats& stats, std::vector<uint8_t>& scratch) {
  HANDLE hf = CreateFileW(p.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hf == INVALID_HANDLE_VALUE) {
    std::fprintf(stderr, "ERROR: cannot open %ls\n", p.wstring().c_str());
    stats.chunks_fail.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  LARGE_INTEGER li{};
  if (!GetFileSizeEx(hf, &li) || li.QuadPart <= 0) {
    CloseHandle(hf);
    return;
  }
  const size_t fsize = size_t(li.QuadPart);
  HANDLE hm = CreateFileMappingW(hf, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (!hm) {
    CloseHandle(hf);
    std::fprintf(stderr, "ERROR: CreateFileMapping failed on %ls\n", p.wstring().c_str());
    stats.chunks_fail.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint8_t* data = static_cast<const uint8_t*>(MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0));
  if (!data) {
    CloseHandle(hm);
    CloseHandle(hf);
    std::fprintf(stderr, "ERROR: MapViewOfFile failed on %ls\n", p.wstring().c_str());
    stats.chunks_fail.fetch_add(1, std::memory_order_relaxed);
    return;
  }

  stats.files_scanned.fetch_add(1, std::memory_order_relaxed);
  stats.bytes_scanned.fetch_add(fsize, std::memory_order_relaxed);

  // Scan file linearly: skip validated PMCQ regions after decompressing & scanning them,
  // and scan raw gaps for uncompressed 0x102A11xx shader containers.
  size_t raw_start = 0;
  size_t pos = 0;
  while (pos + 0x40 <= fsize) {
    const uint8_t* hit = static_cast<const uint8_t*>(std::memchr(data + pos, 'P', fsize - 0x3F - pos));
    if (!hit) break;
    const size_t o = size_t(hit - data);
    if (hit[1] == 'M' && hit[2] == 'C' && hit[3] == 'Q') {
      const uint16_t typ = RdLE16(hit + 4);
      const uint16_t ver = RdLE16(hit + 6);
      const uint32_t doff = RdLE32(hit + 8);
      const uint64_t csize = RdLE64(hit + 16);
      const uint64_t usize = RdLE64(hit + 24);
      if (typ == 1 && ver == 1 && doff == 0x40 && csize > 0x40 && o + csize <= fsize &&
          usize > 0 && usize <= (256ULL << 20)) {
        // Scan preceding raw region first
        if (o > raw_start) {
          ScanBufferForShaders(data + raw_start, o - raw_start, store, stats);
        }
        if (scratch.size() < usize) scratch.resize(usize);
        size_t out_di = 0;
        const bool ok_stream = DecompressPMCQ(hit + doff, size_t(csize - doff), scratch.data(), size_t(usize), out_di);
        const bool known_corrupt = (p.filename().string() == "Game_override.big" && o == 0x3ea23c18ULL &&
                                    p.parent_path().filename().string() == "F2A38609179D32305607F3DA38BE16D3405B617D53");
        if (ok_stream && out_di == usize) {
          stats.chunks_ok.fetch_add(1, std::memory_order_relaxed);
          ScanBufferForShaders(scratch.data(), size_t(usize), store, stats);
          pos = o + size_t(csize);
          raw_start = pos;
          continue;
        } else if (ok_stream && known_corrupt && out_di > 0 && out_di < usize) {
          std::fprintf(stderr, "NOTE: known STFS-corrupt chunk %ls at 0x%llx decoded valid prefix %zu/%llu B\n",
                       p.wstring().c_str(), static_cast<unsigned long long>(o), out_di,
                       static_cast<unsigned long long>(usize));
          stats.source_stfs_corrupt.fetch_add(1, std::memory_order_relaxed);
          ScanBufferForShaders(scratch.data(), out_di, store, stats);
          pos = o + size_t(csize);
          raw_start = pos;
          continue;
        } else {
          std::fprintf(stderr, "FAIL: PMCQ decompress error in %ls at 0x%llx (csize=%llu usize=%llu di=%zu)\n",
                       p.wstring().c_str(), static_cast<unsigned long long>(o),
                       static_cast<unsigned long long>(csize), static_cast<unsigned long long>(usize), out_di);
          stats.chunks_fail.fetch_add(1, std::memory_order_relaxed);
        }
      } else if (ver == 1 && doff == 0x40 && csize > 0x40 && o + csize <= fsize && typ != 1) {
        stats.other_pmcq.fetch_add(1, std::memory_order_relaxed);
      }
    }
    pos = o + 1;
  }
  if (fsize > raw_start) {
    ScanBufferForShaders(data + raw_start, fsize - raw_start, store, stats);
  }

  UnmapViewOfFile(data);
  CloseHandle(hm);
  CloseHandle(hf);
}

bool HasExt(const fs::path& p, const char* ext) {
  std::string e = p.extension().string();
  for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
  return e == ext;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4 || std::string(argv[1]) != "--out") {
    std::fprintf(stderr, "Usage: sd_shader_scan --out <dir> <path1> [path2 ...]\n");
    return 1;
  }
  const fs::path out_dir = argv[2];
  std::error_code ec;
  fs::create_directories(out_dir, ec);

  std::vector<fs::path> inputs;
  for (int i = 3; i < argc; ++i) {
    fs::path p = fs::u8path(argv[i]);
    if (fs::is_regular_file(p, ec)) {
      inputs.push_back(p);
    } else if (fs::is_directory(p, ec)) {
      for (const auto& entry : fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto& ep = entry.path();
        if (HasExt(ep, ".big") || HasExt(ep, ".bin")) {
          inputs.push_back(ep);
        }
      }
    }
  }
  if (inputs.empty()) {
    std::fprintf(stderr, "No input files found.\n");
    return 1;
  }

  // Sort largest files first so multi-thread workers balance cleanly.
  std::sort(inputs.begin(), inputs.end(), [&](const fs::path& a, const fs::path& b) {
    std::error_code e1, e2;
    return fs::file_size(a, e1) > fs::file_size(b, e2);
  });

  UniqueStore store{out_dir};
  Stats stats;
  std::atomic<size_t> next_idx{0};
  const unsigned nthreads = std::max(1u, std::min<unsigned>(8u, std::thread::hardware_concurrency()));
  std::vector<std::thread> workers;
  workers.reserve(nthreads);
  for (unsigned t = 0; t < nthreads; ++t) {
    workers.emplace_back([&] {
      std::vector<uint8_t> scratch;
      scratch.reserve(16u << 20);
      for (;;) {
        const size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
        if (idx >= inputs.size()) break;
        ScanMappedFile(inputs[idx], store, stats, scratch);
      }
    });
  }
  for (auto& th : workers) th.join();

  std::printf("sd_shader_scan complete:\n");
  std::printf("  files_scanned = %llu (%.2f GiB)\n",
              static_cast<unsigned long long>(stats.files_scanned.load()),
              double(stats.bytes_scanned.load()) / (1024.0 * 1024.0 * 1024.0));
  std::printf("  chunks_ok     = %llu\n", static_cast<unsigned long long>(stats.chunks_ok.load()));
  std::printf("  chunks_fail   = %llu\n", static_cast<unsigned long long>(stats.chunks_fail.load()));
  std::printf("  stfs_corrupt  = %llu\n", static_cast<unsigned long long>(stats.source_stfs_corrupt.load()));
  std::printf("  other_pmcq    = %llu\n", static_cast<unsigned long long>(stats.other_pmcq.load()));
  std::printf("  vs_hits       = %llu (unique = %llu)\n",
              static_cast<unsigned long long>(stats.vs_hits.load()),
              static_cast<unsigned long long>(store.vs_unique));
  std::printf("  ps_hits       = %llu (unique = %llu)\n",
              static_cast<unsigned long long>(stats.ps_hits.load()),
              static_cast<unsigned long long>(store.ps_unique));
  std::printf("  total_unique  = %llu (zero_constant_table = %llu)\n",
              static_cast<unsigned long long>(store.vs_unique + store.ps_unique),
              static_cast<unsigned long long>(store.zero_ct_count));
  return stats.chunks_fail.load() == 0 ? 0 : 2;
}
