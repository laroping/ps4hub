#include "../src/partition_scan.h"

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>

using Disk = std::map<uint64_t, std::vector<uint8_t>>; // sparse 512-byte blocks

static void put(Disk &d, uint64_t off, const void *p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    auto &b = d[(off + i) / 512];
    b.resize(512);
    b[(off + i) % 512] = ((const uint8_t *)p)[i];
  }
}
static void le(Disk &d, uint64_t off, uint64_t v, int n) {
  for (int i = 0; i < n; ++i) { uint8_t b = (uint8_t)(v >> (8 * i)); put(d, off + i, &b, 1); }
}
static void ntfs(Disk &d, uint64_t off, uint64_t sectors) {
  put(d, off + 3, "NTFS    ", 8);
  le(d, off + 0x0B, 512, 2);
  le(d, off + 0x28, sectors - 1, 8);
  le(d, off + 510, 0xAA55, 2);
}
static void gptEntry(Disk &d, uint64_t table, int i, uint64_t first, uint64_t last) {
  le(d, table + i * 128, 0xEBD0A0A2, 4);
  le(d, table + i * 128 + 32, first, 8);
  le(d, table + i * 128 + 40, last, 8);
}
static void gptHeader(Disk &d, uint64_t off, uint64_t tableLba) {
  put(d, off, "EFI PART", 8);
  le(d, off + 72, tableLba, 8);
  le(d, off + 80, 128, 4);
  le(d, off + 84, 128, 4);
}
static void protectiveMbr(Disk &d) {
  le(d, 446 + 4, 0xEE, 1); le(d, 446 + 8, 1, 4); le(d, 446 + 12, 0xFFFFFFFF, 4);
  le(d, 510, 0xAA55, 2);
}
static std::vector<PartitionScan::Volume> scan(const Disk &d, uint32_t sector, uint64_t size) {
  return PartitionScan::findNtfs([&](uint64_t off, void *buf, size_t len) {
    assert(off % 512 == 0);
    if (off + len > size) return false;
    std::memset(buf, 0, len);
    for (size_t i = 0; i < len; i += 512) {
      auto it = d.find((off + i) / 512);
      if (it != d.end()) std::memcpy((char *)buf + i, it->second.data(), 512);
    }
    return true;
  }, sector, size);
}

int main() {
  const uint64_t TB = 1ull << 40, MB = 1ull << 20;
  { // Windows GPT data disk > 2 TB: MSR + NTFS
    Disk d; protectiveMbr(d); gptHeader(d, 512, 2);
    gptEntry(d, 1024, 0, 34, 32767);
    gptEntry(d, 1024, 1, 32768, 4 * TB / 512 - 2049);
    ntfs(d, 32768 * 512, 4 * TB / 512 - 34816);
    auto v = scan(d, 512, 4 * TB);
    assert(v.size() == 1 && v[0].index == 2 && v[0].offset == 16 * MB);
    assert(v[0].size == (4 * TB / 512 - 2048 - 32768) * 512);
  }
  { // two NTFS volumes, the second one in a later table block and past 2 TB
    Disk d; protectiveMbr(d); gptHeader(d, 512, 2);
    gptEntry(d, 1024, 0, 2048, 4095); ntfs(d, MB, 2048);
    gptEntry(d, 1024, 40, 3 * TB / 512, 3 * TB / 512 + 9999); ntfs(d, 3 * TB, 10000);
    gptEntry(d, 1024, 41, 9000, 9999); // not NTFS
    auto v = scan(d, 512, 4 * TB);
    assert(v.size() == 2 && v[1].index == 41 && v[1].offset == 3 * TB && v[1].size == 10000 * 512);
  }
  { // 4096-byte logical sectors
    Disk d; protectiveMbr(d); gptHeader(d, 4096, 2);
    gptEntry(d, 8192, 0, 256, 99999); ntfs(d, 256 * 4096, 1000);
    for (uint32_t s : {4096u, 512u}) { // native, and behind a 512e enclosure
      auto v = scan(d, s, TB);
      assert(v.size() == 1 && v[0].offset == 256 * 4096 && v[0].size == (99999ull - 255) * 4096);
    }
  }
  { // primary GPT damaged, backup intact
    Disk d; protectiveMbr(d);
    const uint64_t size = 1024 * MB, last = size / 512 - 1;
    gptHeader(d, last * 512, last - 32);
    gptEntry(d, (last - 32) * 512, 0, 2048, 99999); ntfs(d, MB, 97952);
    assert(scan(d, 512, size).size() == 1);
    assert(scan(d, 512, 0).empty()); // read callback rejects everything
  }
  { // MBR: primary + two logical NTFS partitions
    Disk d; le(d, 510, 0xAA55, 2);
    auto e = [&](uint64_t off, int type, uint64_t first, uint64_t n) {
      le(d, off + 4, type, 1); le(d, off + 8, first, 4); le(d, off + 12, n, 4); };
    e(446, 7, 2048, 5000); ntfs(d, MB, 5000);
    e(462, 0x0F, 10000, 50000);
    uint64_t x = 10000 * 512;
    le(d, x + 510, 0xAA55, 2); e(x + 446, 7, 63, 1000); ntfs(d, x + 63 * 512, 1000); e(x + 462, 5, 20000, 2000);
    uint64_t y = 30000 * 512;
    le(d, y + 510, 0xAA55, 2); e(y + 446, 7, 63, 1500); ntfs(d, y + 63 * 512, 1500);
    e(y + 462, 5, 0, 0);
    auto v = scan(d, 512, 1024 * MB);
    assert(v.size() == 3 && v[0].index == 1 && v[1].index == 5 && v[2].index == 6);
    e(y + 462, 5, 0, 1); // a loop must terminate
    assert(scan(d, 512, 1024 * MB).size() == 3);
  }
  { // no partition table, and foreign or garbage contents
    Disk d; ntfs(d, 0, 2000);
    auto v = scan(d, 512, 2000 * 512);
    assert(v.size() == 1 && v[0].offset == 0 && v[0].size == 2000 * 512);
    Disk ex; put(ex, 3, "EXFAT   ", 8); le(ex, 510, 0xAA55, 2);
    assert(scan(ex, 512, TB).empty());
    assert(scan(Disk{}, 512, TB).empty());
    Disk bad; protectiveMbr(bad); gptHeader(bad, 512, ~0ull); le(bad, 512 + 84, 100, 4);
    assert(scan(bad, 512, TB).empty());
    Disk ff; std::vector<uint8_t> all(64 * 512, 0xFF); put(ff, 0, all.data(), all.size());
    put(ff, 512, "EFI PART", 8); assert(scan(ff, 512, TB).empty());
  }
  std::puts("partition_scan: PASS");
}
