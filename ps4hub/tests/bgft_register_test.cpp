#include "../src/bgft_register.h"

#undef NDEBUG
#include <cassert>
#include <cstring>
#include <map>
#include <string>

int g_sleeps = 0;

struct Task { std::string cid; int sub; uint64_t total, done, rate; int32_t error; bool paused; };
static std::map<int, Task> g_tasks;
static int g_next = 100, g_registers = 0;
static int32_t g_force = 0;
void onSleep() { for (auto &t : g_tasks) if (!t.second.paused && !t.second.error) t.second.done += t.second.rate; }

static int32_t reg(Bgft::DownloadParam *p, int32_t *id) {
  ++g_registers;
  if (g_force) return g_force;
  int sub = !std::strcmp(p->packageType, "PS4DP") ? 8 : !std::strcmp(p->packageType, "PS4AC") ? 7 : 6;
  for (auto &t : g_tasks) if (t.second.cid == p->id && t.second.sub == sub) return Bgft::kErrTaskDuplicated;
  g_tasks[*id = g_next++] = {p->id, sub, p->packageSize, 0, 10, 0, false};
  return 0;
}
static int32_t stop(int32_t id) { g_tasks[id].paused = true; return 0; }
static int32_t resume(int32_t id) { g_tasks[id].paused = false; return 0; }
static int32_t unreg(int32_t id) { return g_tasks.erase(id) ? 0 : (int32_t)0x80990019; }
static int32_t prog(int32_t id, Bgft::TaskProgress *p) {
  auto it = g_tasks.find(id);
  if (it == g_tasks.end()) return (int32_t)0x80990019;
  p->errorResult = it->second.error; p->lengthTotal = it->second.total; p->transferredTotal = it->second.done;
  return 0;
}
static int32_t find(const char *cid, int32_t sub, int32_t *id) {
  for (auto &t : g_tasks) if (t.second.cid == cid && t.second.sub == sub) { *id = t.first; return 0; }
  return (int32_t)0x80990019;
}

static bool g_debugRefuses = false;
static int32_t dbg(Bgft::DownloadParam *p, int32_t *id) {
  if (g_debugRefuses) { ++g_registers; return Bgft::kErrTaskDuplicated; }
  return reg(p, id);
}

int main() {
  Bgft::Api api{reg, dbg, resume, stop, stop, resume, unreg, prog, find};
  Bgft::DownloadParam p{};
  p.id = "UP0000-CUSA00001_00-AAAAAAAAAAAAAAAA"; p.packageType = "PS4GD"; p.packageSize = 1000;
  auto run = [&](std::map<int, Task> tasks, int32_t &id, uint32_t type = 0x1A) {
    g_tasks = tasks; g_registers = g_sleeps = 0; id = -1;
    p.packageType = type == 0x1E ? "PS4DP" : type == 0x1B ? "PS4AC" : "PS4GD";
    return Bgft::registerPackage(api, p, type == 0x1E, type, id);
  };
  int32_t id;
  // Nothing in the way: a single registration, no waiting.
  assert(run({}, id) == 0 && id >= 100 && g_registers == 1 && g_sleeps == 0);
  // Failed leftover: replaced at once.
  assert(run({{5, {p.id, 6, 1000, 3, 0, -1, false}}}, id) == 0 && id >= 100 && !g_tasks.count(5) && g_sleeps == 0);
  // Stuck without an error: replaced after watching it.
  assert(run({{5, {p.id, 6, 1000, 3, 0, 0, false}}}, id) == 0 && id >= 100 && !g_tasks.count(5) && g_sleeps == 8);
  // Really downloading the same file: keep it.
  assert(run({{5, {p.id, 6, 1000, 3, 10, 0, false}}}, id) == 0 && id == 5 && g_tasks.count(5));
  // Paused download of the same file: continue it, progress is not lost.
  assert(run({{5, {p.id, 6, 1000, 500, 10, 0, true}}}, id) == 0 && id == 5 && g_tasks[5].done > 500);
  // Another version with the same content id is running: refuse, keep it.
  assert(run({{5, {p.id, 6, 777, 3, 10, 0, false}}}, id) == Bgft::kErrTaskDuplicated && g_tasks.count(5));
  // A patch leftover must never cost the running game download.
  assert(run({{5, {p.id, 6, 9000, 3, 10, 0, false}}, {6, {p.id, 8, 1000, 3, 0, -1, false}}}, id, 0x1E) == 0 &&
         g_tasks.count(5) && !g_tasks.count(6));
  assert(run({{5, {p.id, 7, 1000, 3, 0, -1, false}}}, id, 0x1B) == 0 && !g_tasks.count(5));
  // Other errors are passed through, with the debug entry as fallback only.
  g_force = Bgft::kErrAlreadyInstalled;
  assert(run({}, id) == Bgft::kErrAlreadyInstalled && g_registers == 1);
  g_force = (int32_t)0x80990004;
  assert(run({}, id) == g_force && g_registers == 2);
  g_force = 0;
  // The debug entry refuses a patch that registerTask accepts.
  g_debugRefuses = true;
  assert(run({}, id, 0x1E) == 0 && id >= 100 && g_registers == 2 && g_sleeps == 0);
  g_debugRefuses = false;
  // Firmware without the optional calls: report the error.
  api.findTaskByContentId = nullptr;
  assert(run({{5, {p.id, 6, 1000, 3, 0, -1, false}}}, id) == Bgft::kErrTaskDuplicated && g_tasks.count(5));
  std::puts("bgft_register: PASS");
}
