#pragma once
// Finds NTFS volumes on a raw disk by reading its partition table directly.
//
// The kernel only creates /dev/daXsY nodes for MBR slices. Depending on the
// firmware a GPT disk shows up as /dev/daX alone, so the volumes have to be
// located by offset. Plain C++ with a read callback: no PS4 dependencies, see
// tests/partition_scan_test.cpp.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace PartitionScan {

struct Volume {
  int index = 0;       // 1-based partition number, 0 = no partition table
  uint64_t offset = 0; // bytes from the start of the disk
  uint64_t size = 0;   // bytes
};

// Reads exactly `len` bytes at absolute byte offset `off`.
using ReadFn = std::function<bool(uint64_t off, void *buf, size_t len)>;

// True for a sector that is a real NTFS boot sector.
bool isNtfsBootSector(const uint8_t *sector);

// `sectorSize` is the logical sector size of the device (512 or 4096).
// `diskSize` is only used to find the backup GPT; pass 0 when unknown.
std::vector<Volume> findNtfs(const ReadFn &read, uint32_t sectorSize,
                             uint64_t diskSize = 0);

} // namespace PartitionScan
