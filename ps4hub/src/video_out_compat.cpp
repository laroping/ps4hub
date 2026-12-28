// Keeps the video output at 1080p, whatever the TV mode is.
//
// The SDL2 port sizes its frame buffers from sceVideoOutGetResolutionStatus().
// On a PS4 Pro set to 2160p that reports 3840x2160, but the app runs in base
// mode, where sceVideoOutRegisterBuffers() rejects 4K buffers: SDL_Init failed
// and the app dropped back to the home screen (GitHub issue #3). The UI is
// drawn for 1920x1080 and the console scales that to any output mode, HDR
// included, so report 1080p to SDL.
//
// Linked with --wrap=sceVideoOutGetResolutionStatus (see Makefile/build.sh).
#include <cstdint>
#include <cstdio>

#include <orbis/VideoOut.h>

#include "config.h"

extern "C" {

int32_t
__real_sceVideoOutGetResolutionStatus(int32_t handle,
                                      OrbisVideoOutResolutionStatus *status);

int32_t
__wrap_sceVideoOutGetResolutionStatus(int32_t handle,
                                      OrbisVideoOutResolutionStatus *status) {
  int32_t rc = __real_sceVideoOutGetResolutionStatus(handle, status);
  if (rc == 0 && status &&
      (status->width != SCREEN_WIDTH || status->height != SCREEN_HEIGHT)) {
    std::printf("[PS4Hub] video output is %ux%u, rendering at %dx%d\n",
                status->width, status->height, SCREEN_WIDTH, SCREEN_HEIGHT);
    status->width = SCREEN_WIDTH;
    status->height = SCREEN_HEIGHT;
  }
  return rc;
}

} // extern "C"
