#include "partition_scan.h"

#include <cstring>

namespace {

constexpr size_t kBlock = 4096; // multiple of every supported sector size
constexpr uint32_t kMaxGptEntries = 1024;
constexpr int kMaxLogical = 64;

uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
uint64_t le64(const uint8_t *p) {
  return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

bool isExtended(uint8_t type) {
  return type == 0x05 || type == 0x0F || type == 0x85;
}

uint64_t volumeSizeFromBoot(const uint8_t *s) {
  // The NTFS sector count excludes the backup boot sector at the very end.
  return (le64(s + 0x28) + 1) * le16(s + 0x0B);
}

using PartitionScan::ReadFn;
using PartitionScan::Volume;

void addIfNtfs(const ReadFn &read, int index, uint64_t offset, uint64_t size,
               std::vector<Volume> &out) {
  for (const auto &v : out)
    if (v.offset == offset)
      return;
  uint8_t boot[kBlock];
  if (!read(offset, boot, sizeof(boot)) ||
      !PartitionScan::isNtfsBootSector(boot))
    return;
  Volume v;
  v.index = index;
  v.offset = offset;
  v.size = size ? size : volumeSizeFromBoot(boot);
  out.push_back(v);
}

// `headerOffset` is where the "EFI PART" header is expected. Returns false
// when there is no usable GPT there.
bool readGpt(const ReadFn &read, uint64_t headerOffset, uint32_t lba,
             std::vector<Volume> &out) {
  uint8_t buf[kBlock];
  // Keep device reads block aligned: the primary header sits at LBA 1.
  uint64_t base = headerOffset - headerOffset % lba;
  size_t len = lba;
  if (!read(base, buf, len) || std::memcmp(buf, "EFI PART", 8) != 0)
    return false;
  uint64_t tableLba = le64(buf + 72);
  uint32_t count = le32(buf + 80);
  uint32_t entrySize = le32(buf + 84);
  if (tableLba == 0 || tableLba > (UINT64_MAX / lba) || entrySize < 128 ||
      entrySize > kBlock || (entrySize & (entrySize - 1)) != 0 || count == 0)
    return false;
  if (count > kMaxGptEntries)
    count = kMaxGptEntries;

  static const uint8_t kZeroGuid[16] = {};
  const uint32_t perBlock = (uint32_t)(kBlock / entrySize);
  for (uint32_t i = 0; i < count; i += perBlock) {
    if (!read(tableLba * lba + (uint64_t)i * entrySize, buf, kBlock))
      break;
    for (uint32_t j = 0; j < perBlock && i + j < count; ++j) {
      const uint8_t *e = buf + (size_t)j * entrySize;
      if (std::memcmp(e, kZeroGuid, 16) == 0)
        continue;
      uint64_t first = le64(e + 32), last = le64(e + 40);
      if (first == 0 || last < first || last >= UINT64_MAX / lba)
        continue;
      addIfNtfs(read, (int)(i + j + 1), first * lba, (last - first + 1) * lba,
                out);
    }
  }
  return true;
}

void readMbr(const ReadFn &read, const uint8_t *mbr, uint32_t lba,
             std::vector<Volume> &out) {
  for (int i = 0; i < 4; ++i) {
    const uint8_t *e = mbr + 446 + i * 16;
    uint8_t type = e[4];
    uint64_t first = le32(e + 8), sectors = le32(e + 12);
    if (type == 0 || first == 0 || sectors == 0)
      continue;
    if (!isExtended(type)) {
      addIfNtfs(read, i + 1, first * lba, sectors * lba, out);
      continue;
    }
    // Logical partitions: a chain of one-entry tables inside the extended one.
    uint64_t ebr = first;
    for (int n = 0; n < kMaxLogical; ++n) {
      uint8_t s[kBlock];
      if (!read(ebr * lba, s, lba) || s[510] != 0x55 || s[511] != 0xAA)
        break;
      const uint8_t *part = s + 446, *next = s + 462;
      uint64_t rel = le32(part + 8), cnt = le32(part + 12);
      if (part[4] != 0 && rel && cnt)
        addIfNtfs(read, 5 + n, (ebr + rel) * lba, cnt * lba, out);
      uint64_t link = le32(next + 8);
      if (!isExtended(next[4]) || link == 0 || first + link <= ebr)
        break; // end of the chain (or a loop)
      ebr = first + link;
    }
  }
}

} // namespace

namespace PartitionScan {

bool isNtfsBootSector(const uint8_t *s) {
  return std::memcmp(s + 3, "NTFS    ", 8) == 0;
}

std::vector<Volume> findNtfs(const ReadFn &read, uint32_t sectorSize,
                             uint64_t diskSize) {
  std::vector<Volume> out;
  if (sectorSize != 512 && sectorSize != 4096)
    return out;
  uint8_t first[kBlock];
  if (!read(0, first, sizeof(first)))
    return out;

  // Formatted without a partition table.
  if (isNtfsBootSector(first)) {
    Volume v;
    v.size = volumeSizeFromBoot(first);
    out.push_back(v);
    return out;
  }

  // Some USB enclosures change the sector size they report, so a GPT written
  // elsewhere may use the other unit. The header position tells which.
  const uint32_t other = sectorSize == 512 ? 4096 : 512;
  bool gpt = readGpt(read, sectorSize, sectorSize, out);
  if (!gpt)
    gpt = readGpt(read, other, other, out);
  if (!gpt && diskSize > sectorSize * 2ull) // damaged primary: use the backup
    gpt = readGpt(read, (diskSize / sectorSize - 1) * sectorSize, sectorSize,
                  out);
  if (gpt)
    return out;

  if (first[510] == 0x55 && first[511] == 0xAA)
    readMbr(read, first, sectorSize, out);
  return out;
}

} // namespace PartitionScan
