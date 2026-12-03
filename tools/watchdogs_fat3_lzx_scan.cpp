// Disrupt Engine FAT3 ("3TAF" v8) + XMemCompress (0x0FF512EE LZX) Xbox 360 shader scanner
// for Watch Dogs (555308B7).
// Extracts unique Xenos vertex/pixel shader containers (0x102A11xx) into <out_dir> as
// {vs,ps}_<xxh3_64>.bin, preloading existing filenames so duplicates are skipped.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#include "lzx.h"
#include "mspack.h"
#include "system.h"
#include "xxhash.h"

namespace fs = std::filesystem;

namespace {

inline uint32_t Be32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline uint32_t Le32(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
         (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

struct MemReader {
  const uint8_t *data;
  size_t size;
  size_t pos;
};

struct MemWriter {
  uint8_t *data;
  size_t capacity;
  size_t pos;
};

struct MemFile {
  bool is_write;
  MemReader r;
  MemWriter w;
};

struct mspack_file *MemOpen(struct mspack_system *, const char *, int) {
  return nullptr;
}
void MemClose(struct mspack_file *) {}

int MemRead(struct mspack_file *file, void *buffer, int bytes) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf || mf->is_write || bytes < 0)
    return -1;
  size_t avail = (mf->r.pos < mf->r.size) ? (mf->r.size - mf->r.pos) : 0;
  size_t n = std::min<size_t>(static_cast<size_t>(bytes), avail);
  if (n > 0) {
    std::memcpy(buffer, mf->r.data + mf->r.pos, n);
    mf->r.pos += n;
  }
  return static_cast<int>(n);
}

int MemWrite(struct mspack_file *file, void *buffer, int bytes) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf || !mf->is_write || bytes < 0)
    return -1;
  size_t n = static_cast<size_t>(bytes);
  if (mf->w.pos + n > mf->w.capacity)
    return -1;
  if (n > 0) {
    std::memcpy(mf->w.data + mf->w.pos, buffer, n);
    mf->w.pos += n;
  }
  return static_cast<int>(n);
}

int MemSeek(struct mspack_file *file, off_t offset, int mode) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf)
    return -1;
  size_t sz = mf->is_write ? mf->w.capacity : mf->r.size;
  size_t cur = mf->is_write ? mf->w.pos : mf->r.pos;
  int64_t next = 0;
  if (mode == MSPACK_SYS_SEEK_START)
    next = offset;
  else if (mode == MSPACK_SYS_SEEK_CUR)
    next = static_cast<int64_t>(cur) + offset;
  else if (mode == MSPACK_SYS_SEEK_END)
    next = static_cast<int64_t>(sz) + offset;
  else
    return -1;
  if (next < 0 || static_cast<size_t>(next) > sz)
    return -1;
  if (mf->is_write)
    mf->w.pos = static_cast<size_t>(next);
  else
    mf->r.pos = static_cast<size_t>(next);
  return 0;
}

off_t MemTell(struct mspack_file *file) {
  auto *mf = reinterpret_cast<MemFile *>(file);
  if (!mf)
    return 0;
  return static_cast<off_t>(mf->is_write ? mf->w.pos : mf->r.pos);
}

void MemMessage(struct mspack_file *, const char *, ...) {}
void *MemAlloc(struct mspack_system *, size_t bytes) {
  return std::malloc(bytes);
}
void MemFree(void *ptr) { std::free(ptr); }
void MemCopy(void *src, void *dest, size_t bytes) {
  std::memcpy(dest, src, bytes);
}

struct mspack_system g_mem_sys = {
    MemOpen,    MemClose, MemRead, MemWrite, MemSeek, MemTell,
    MemMessage, MemAlloc, MemFree, MemCopy,  nullptr,
};

bool DecompXMemBlock(const uint8_t *bp, size_t csz, uint8_t *out, size_t usz,
                     int wbits) {
  std::vector<uint8_t> stripped;
  size_t pos = 0;
  size_t u_acc = 0;
  while (pos + 2 <= csz && u_acc < usz) {
    uint32_t sub_u = 0x8000;
    uint32_t sub_c = 0;
    if (bp[pos] == 0xFF) {
      if (pos + 5 > csz)
        break;
      sub_u = (uint32_t(bp[pos + 1]) << 8) | bp[pos + 2];
      sub_c = (uint32_t(bp[pos + 3]) << 8) | bp[pos + 4];
      pos += 5;
    } else {
      sub_c = (uint32_t(bp[pos]) << 8) | bp[pos + 1];
      pos += 2;
    }
    if (sub_c == 0 || pos + sub_c > csz)
      break;
    stripped.insert(stripped.end(), bp + pos, bp + pos + sub_c);
    pos += sub_c;
    u_acc += sub_u;
  }

  const uint8_t *feed_ptr = stripped.empty() ? bp : stripped.data();
  size_t feed_sz = stripped.empty() ? csz : stripped.size();

  MemFile fin{};
  fin.is_write = false;
  fin.r = {feed_ptr, feed_sz, 0};
  MemFile fout{};
  fout.is_write = true;
  fout.w = {out, usz, 0};

  struct lzxd_stream *lzx = lzxd_init(
      &g_mem_sys, reinterpret_cast<struct mspack_file *>(&fin),
      reinterpret_cast<struct mspack_file *>(&fout), wbits, 0, 0x8000,
      static_cast<off_t>(usz), 0);
  if (!lzx)
    return false;
  int err = lzxd_decompress(lzx, static_cast<off_t>(usz));
  lzxd_free(lzx);
  return err == MSPACK_ERR_OK;
}

bool DecompressXMem0FF512EE(const uint8_t *blob, size_t csize,
                            std::vector<uint8_t> &out) {
  if (csize < 0x30 || Be32(blob) != 0x0FF512EEu)
    return false;

  uint32_t window_size = Be32(blob + 0x10);
  uint32_t part_size = Be32(blob + 0x14);
  if (window_size == 0)
    window_size = 0x8000;
  int wbits = 15;
  while (wbits < 21 && (1u << wbits) < window_size)
    ++wbits;

  uint64_t uncomp_size = (uint64_t(Be32(blob + 0x18)) << 32) | Be32(blob + 0x1C);
  if (uncomp_size == 0 || uncomp_size > 256ull * 1024 * 1024)
    return false;

  out.resize(static_cast<size_t>(uncomp_size));
  size_t p = 0x30;
  uint64_t out_pos = 0;

  while (out_pos < uncomp_size && p + 4 <= csize) {
    uint32_t blk_c = Be32(blob + p);
    p += 4;
    if (blk_c == 0 || p + blk_c > csize)
      return false;

    const uint8_t *bp = blob + p;
    size_t sp = 0;
    uint64_t blk_u_calc = 0;
    while (sp + 2 <= blk_c && blk_u_calc < (uncomp_size - out_pos)) {
      uint32_t sub_u = 0x8000;
      uint32_t sub_c = 0;
      if (bp[sp] == 0xFF) {
        if (sp + 5 > blk_c)
          break;
        sub_u = (uint32_t(bp[sp + 1]) << 8) | bp[sp + 2];
        sub_c = (uint32_t(bp[sp + 3]) << 8) | bp[sp + 4];
        sp += 5;
      } else {
        sub_c = (uint32_t(bp[sp]) << 8) | bp[sp + 1];
        sp += 2;
      }
      if (sub_c == 0 || sp + sub_c > blk_c)
        break;
      sp += sub_c;
      blk_u_calc += sub_u;
    }

    uint64_t rem = uncomp_size - out_pos;
    uint64_t blk_u = blk_u_calc > 0 ? std::min<uint64_t>(blk_u_calc, rem)
                                    : std::min<uint64_t>(part_size ? part_size : 0x8000u, rem);
    if (blk_u == 0)
      return false;

    if (!DecompXMemBlock(bp, blk_c, out.data() + out_pos,
                         static_cast<size_t>(blk_u), wbits)) {
      return false;
    }
    p += blk_c;
    out_pos += blk_u;
  }

  return out_pos == uncomp_size;
}

struct Stats {
  uint64_t entries_total = 0;
  uint64_t comp_counts[4] = {0, 0, 0, 0};
  uint64_t lzx_ok = 0;
  uint64_t lzx_fail = 0;
  uint64_t hits_total = 0;
  uint64_t vs_new = 0;
  uint64_t ps_new = 0;
};

void ScanBuffer(const uint8_t *buf, size_t len, const fs::path &out_dir,
                std::unordered_set<uint64_t> &seen_hashes, Stats &st) {
  if (len < 0x24)
    return;
  for (size_t i = 0; i + 0x24 <= len; ++i) {
    if (buf[i] != 0x10 || buf[i + 1] != 0x2A || buf[i + 2] != 0x11)
      continue;
    uint32_t flags = Be32(buf + i);
    uint32_t virt = Be32(buf + i + 4);
    uint32_t phys = Be32(buf + i + 8);
    uint32_t ct = Be32(buf + i + 0x10);
    uint32_t dt = Be32(buf + i + 0x14);
    uint32_t so = Be32(buf + i + 0x10 + 8);
    if (virt < 0x24 || virt >= 0x10000 || phys == 0 || phys >= 0x100000)
      continue;
    if (i + virt + phys > len)
      continue;
    if (ct >= virt || dt >= virt || so < 0x24 || so + 8 > virt)
      continue;
    uint32_t poff = Be32(buf + i + so);
    uint32_t psize = Be32(buf + i + so + 4);
    if (poff + psize != phys)
      continue;

    size_t blob_sz = size_t(virt) + size_t(phys);
    uint64_t h = XXH3_64bits(buf + i, blob_sz);
    st.hits_total++;
    bool is_vs = (flags & 1u) != 0;
    uint64_t key = h ^ (is_vs ? 0x9E3779B97F4A7C15ull : 0ull);
    if (seen_hashes.insert(key).second) {
      char name[64];
      std::snprintf(name, sizeof(name), "%s_%016llx.bin", is_vs ? "vs" : "ps",
                    static_cast<unsigned long long>(h));
      fs::path dst = out_dir / name;
      if (!fs::exists(dst)) {
        FILE *fp = std::fopen(dst.string().c_str(), "wb");
        if (fp) {
          std::fwrite(buf + i, 1, blob_sz, fp);
          std::fclose(fp);
        }
      }
      if (is_vs)
        st.vs_new++;
      else
        st.ps_new++;
    }
    i += blob_sz - 1;
  }
}

bool Seek64(FILE *fp, uint64_t off) {
#ifdef _WIN32
  return _fseeki64(fp, static_cast<__int64>(off), SEEK_SET) == 0;
#else
  return fseeko(fp, static_cast<off_t>(off), SEEK_SET) == 0;
#endif
}

bool ScanFat3Archive(const fs::path &fat_path, const fs::path &out_dir,
                     std::unordered_set<uint64_t> &seen_hashes,
                     Stats &global_st) {
  fs::path dat_path = fat_path;
  dat_path.replace_extension(".dat");

  FILE *ffat = std::fopen(fat_path.string().c_str(), "rb");
  if (!ffat) {
    std::fprintf(stderr, "error: cannot open %s\n", fat_path.string().c_str());
    return false;
  }
  uint8_t hdr[16];
  if (std::fread(hdr, 1, 16, ffat) != 16 || std::memcmp(hdr, "3TAF", 4) != 0) {
    std::fprintf(stderr, "error: invalid FAT3 header in %s\n",
                 fat_path.string().c_str());
    std::fclose(ffat);
    return false;
  }
  uint32_t ver = Le32(hdr + 4);
  uint32_t flags = Le32(hdr + 8);
  uint32_t count = Le32(hdr + 12);
  std::vector<uint8_t> table(size_t(count) * 16);
  if (count > 0 && std::fread(table.data(), 1, table.size(), ffat) != table.size()) {
    std::fprintf(stderr, "error: truncated FAT3 table in %s\n",
                 fat_path.string().c_str());
    std::fclose(ffat);
    return false;
  }
  std::fclose(ffat);

  FILE *fdat = std::fopen(dat_path.string().c_str(), "rb");
  if (!fdat) {
    std::fprintf(stderr, "error: cannot open %s\n", dat_path.string().c_str());
    return false;
  }

  Stats st{};
  std::vector<uint8_t> raw;
  std::vector<uint8_t> decomp;

  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t *e = table.data() + size_t(i) * 16;
    uint32_t w0 = Le32(e);
    uint32_t w1 = Le32(e + 4);
    uint32_t w2 = Le32(e + 8);
    uint32_t w3 = Le32(e + 12);

    uint32_t comp = w1 & 3u;
    uint32_t csize = w2 & 0x1FFFFFFFu;
    uint64_t offset = (uint64_t(w3) << 3) | (w2 >> 29);

    st.entries_total++;
    st.comp_counts[comp]++;

    if (csize == 0)
      continue;
    if (csize > 256u * 1024u * 1024u)
      continue;

    if (comp != 0 && comp != 3)
      continue;

    raw.resize(csize);
    if (!Seek64(fdat, offset) ||
        std::fread(raw.data(), 1, csize, fdat) != csize) {
      std::fprintf(stderr, "warn: short read idx=%u off=0x%llx csize=%u in %s\n",
                   i, static_cast<unsigned long long>(offset), csize,
                   dat_path.filename().string().c_str());
      continue;
    }

    if (comp == 0) {
      ScanBuffer(raw.data(), raw.size(), out_dir, seen_hashes, st);
    } else { // comp == 3
      if (DecompressXMem0FF512EE(raw.data(), raw.size(), decomp)) {
        st.lzx_ok++;
        ScanBuffer(decomp.data(), decomp.size(), out_dir, seen_hashes, st);
      } else {
        st.lzx_fail++;
        if (st.lzx_fail <= 5) {
          std::fprintf(stderr,
                       "warn: LZX fail idx=%u hash=0x%08x off=0x%llx csize=%u "
                       "w1=0x%08x magic=0x%08x in %s\n",
                       i, w0, static_cast<unsigned long long>(offset), csize,
                       w1, csize >= 4 ? Be32(raw.data()) : 0u,
                       dat_path.filename().string().c_str());
        }
      }
    }
  }
  std::fclose(fdat);

  std::printf(
      "[FAT3] %s (v%u flags=0x%x): entries=%llu [c0=%llu c1=%llu c2=%llu "
      "c3=%llu] lzx_ok=%llu lzx_fail=%llu hits=%llu new_vs=%llu new_ps=%llu\n",
      fat_path.filename().string().c_str(), ver, flags,
      static_cast<unsigned long long>(st.entries_total),
      static_cast<unsigned long long>(st.comp_counts[0]),
      static_cast<unsigned long long>(st.comp_counts[1]),
      static_cast<unsigned long long>(st.comp_counts[2]),
      static_cast<unsigned long long>(st.comp_counts[3]),
      static_cast<unsigned long long>(st.lzx_ok),
      static_cast<unsigned long long>(st.lzx_fail),
      static_cast<unsigned long long>(st.hits_total),
      static_cast<unsigned long long>(st.vs_new),
      static_cast<unsigned long long>(st.ps_new));

  global_st.entries_total += st.entries_total;
  for (int k = 0; k < 4; ++k)
    global_st.comp_counts[k] += st.comp_counts[k];
  global_st.lzx_ok += st.lzx_ok;
  global_st.lzx_fail += st.lzx_fail;
  global_st.hits_total += st.hits_total;
  global_st.vs_new += st.vs_new;
  global_st.ps_new += st.ps_new;
  return true;
}

} // namespace

int main(int argc, char **argv) {
  int selftest = 0;
  MSPACK_SYS_SELFTEST(selftest);
  if (selftest != MSPACK_ERR_OK) {
    std::fprintf(stderr, "libmspack selftest failed: %d\n", selftest);
    return 1;
  }
  if (argc < 3) {
    std::fprintf(stderr,
                 "usage: watchdogs_fat3_lzx_scan <out_dir> <file.fat> [...]\n");
    return 2;
  }
  fs::path out_dir = argv[1];
  fs::create_directories(out_dir);

  std::unordered_set<uint64_t> seen_hashes;
  size_t pre_vs = 0, pre_ps = 0;
  for (const auto &entry : fs::directory_iterator(out_dir)) {
    if (!entry.is_regular_file())
      continue;
    std::string fn = entry.path().filename().string();
    if (fn.size() == 23 && fn.ends_with(".bin") &&
        (fn.starts_with("vs_") || fn.starts_with("ps_"))) {
      uint64_t h = std::strtoull(fn.substr(3, 16).c_str(), nullptr, 16);
      bool is_vs = fn.starts_with("vs_");
      if (is_vs)
        pre_vs++;
      else
        pre_ps++;
      seen_hashes.insert(h ^ (is_vs ? 0x9E3779B97F4A7C15ull : 0ull));
    }
  }
  std::printf("Preloaded %zu existing containers (VS=%zu, PS=%zu) from %s\n",
              seen_hashes.size(), pre_vs, pre_ps, out_dir.string().c_str());

  Stats global_st{};
  for (int i = 2; i < argc; ++i) {
    fs::path p = argv[i];
    if (!fs::exists(p)) {
      std::fprintf(stderr, "warn: missing path %s\n", p.string().c_str());
      continue;
    }
    ScanFat3Archive(p, out_dir, seen_hashes, global_st);
  }

  size_t total_vs = pre_vs + static_cast<size_t>(global_st.vs_new);
  size_t total_ps = pre_ps + static_cast<size_t>(global_st.ps_new);
  std::printf(
      "TOTAL: entries=%llu lzx_ok=%llu lzx_fail=%llu hits=%llu "
      "new_vs=%llu new_ps=%llu total_unique=%zu (VS=%zu, PS=%zu)\n",
      static_cast<unsigned long long>(global_st.entries_total),
      static_cast<unsigned long long>(global_st.lzx_ok),
      static_cast<unsigned long long>(global_st.lzx_fail),
      static_cast<unsigned long long>(global_st.hits_total),
      static_cast<unsigned long long>(global_st.vs_new),
      static_cast<unsigned long long>(global_st.ps_new),
      seen_hashes.size(), total_vs, total_ps);
  return global_st.lzx_fail == 0 ? 0 : 3;
}
