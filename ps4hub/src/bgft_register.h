#pragma once
// Package registration with recovery from leftover downloads.
#include <unistd.h>

#include <cstdio>

#include "bgft_api.h"

namespace Bgft {

inline bool isDuplicate(int32_t rc) {
  return rc == kErrTaskDuplicated || rc == kErrAlreadyDownloading;
}

inline int32_t taskSubType(uint32_t contentType) {
  switch (contentType) {
  case 0x1B:
  case 0x1C:
    return 7; // GAME_AC
  case 0x1E:
    return 8; // GAME_PATCH
  default:
    return 6; // GAME
  }
}

inline int32_t registerOnce(const Api &bgft, DownloadParam &p, bool patch,
                            int32_t &taskId) {
  // For patches we try the debug register entry first (that's what RPI
  // NextGen uses). If it fails (e.g. the FW's BGFT rejects a patch whose
  // base game was installed via a different path) fall back to the normal
  // registerTask; some firmwares accept patches through it too.
  auto first = patch && bgft.debugRegisterPkg ? bgft.debugRegisterPkg
                                              : bgft.registerTask;
  auto second = first == bgft.registerTask ? bgft.debugRegisterPkg
                                           : bgft.registerTask;
  const int32_t rc = first(&p, &taskId);
  if (rc == 0 || rc == kErrAlreadyInstalled || !second)
    return rc;
  const int32_t rc2 = second(&p, &taskId);
  // Keep the duplicate code: it is the one registerPackage() can act on.
  return rc2 != 0 && isDuplicate(rc) ? rc : rc2;
}

// True while the console is still downloading or installing this task. Watches
// it for up to two seconds, since a stuck task reports no error at all.
inline bool taskIsAlive(const Api &bgft, int32_t id,
                        const TaskProgress &first) {
  for (int i = 0; i < 8; ++i) {
    usleep(250 * 1000);
    TaskProgress now{};
    if (bgft.getProgress(id, &now) != 0 || now.errorResult != 0)
      return false;
    if (now.transferredTotal != first.transferredTotal ||
        now.preparingPercent != first.preparingPercent ||
        now.localCopyPercent != first.localCopyPercent)
      return true;
  }
  return false;
}

// Registers the package. A failed or abandoned download of the same package
// stays in Notifications > Downloads and makes BGFT refuse a new one with
// 0x80990015 / 0x80990086 (GitHub issue #4). Continue that download when it
// still works, otherwise remove the leftover and register once more. A running
// download of a different file with the same content id is left alone.
inline int32_t registerPackage(const Api &bgft, DownloadParam &p, bool patch,
                               uint32_t contentType, int32_t &taskId) {
  int32_t rc = registerOnce(bgft, p, patch, taskId);
  if (!isDuplicate(rc) || !bgft.findTaskByContentId || !bgft.unregisterTask)
    return rc;
  int32_t old = kInvalidTask;
  if (bgft.findTaskByContentId(p.id, taskSubType(contentType), &old) != 0 ||
      old < 0)
    return rc;

  TaskProgress prog{};
  if (bgft.getProgress(old, &prog) == 0 && prog.errorResult == 0) {
    const bool sameFile = prog.lengthTotal == p.packageSize;
    if (sameFile && bgft.resumeTask)
      bgft.resumeTask(old); // no effect unless it was paused
    if (taskIsAlive(bgft, old, prog)) {
      if (!sameFile)
        return rc;
      taskId = old;
      return 0;
    }
  }
  if (bgft.stopTask)
    bgft.stopTask(old);
  if (bgft.unregisterTask(old) != 0)
    return rc;
  std::printf("[PS4Hub] removed stale download task %d of %s\n", old, p.id);
  taskId = kInvalidTask;
  return registerOnce(bgft, p, patch, taskId);
}

} // namespace Bgft
