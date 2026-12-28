#include "../src/copy_pipeline.h"
#include "../src/http_range.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>

bool g_failThreadCreate = false;
using namespace CopyPipeline;

static void range(const char *hdr, uint64_t total, HttpRange::Kind k, uint64_t s, uint64_t e) {
  auto r = HttpRange::parse(std::string("get /x http/1.1\r\nhost: a") + hdr + "\r\naccept: */*", total);
  assert(r.kind == k);
  if (k != HttpRange::Kind::Unsatisfiable) assert(r.start == s && r.end == e);
}

int main() {
  using K = HttpRange::Kind;
  range("", 1000, K::None, 0, 999);
  range("\r\nrange: bytes=0-99", 1000, K::Partial, 0, 99);
  range("\r\nrange: bytes=900-", 1000, K::Partial, 900, 999);
  range("\r\nrange: bytes=0-1048575", 300000, K::Partial, 0, 299999); // small pkg
  range("\r\nrange: bytes=500-4000000", 1000, K::Partial, 500, 999);
  range("\r\nrange: bytes=-100", 1000, K::Partial, 900, 999);
  range("\r\nrange: bytes=-5000", 1000, K::Partial, 0, 999);
  range("\r\nrange: bytes=1000-", 1000, K::Unsatisfiable, 0, 0);
  range("\r\nrange: bytes=0-0", 0, K::Unsatisfiable, 0, 0);
  range("\r\nrange: bytes=5-2", 1000, K::None, 0, 999);
  range("\r\nrange: bytes=abc", 1000, K::None, 0, 999);
  { // header at the very end of the request head
    auto r = HttpRange::parse("get / http/1.1\r\nrange: bytes=10-19", 100);
    assert(r.kind == K::Partial && r.start == 10 && r.end == 19);
  }

  const size_t block = 64 * 1024;
  for (bool noThread : {false, true}) {
    g_failThreadCreate = noThread;
    for (uint64_t total : {(uint64_t)1, (uint64_t)block - 1, (uint64_t)block, (uint64_t)block * 4, (uint64_t)5000003}) {
      std::vector<char> src(total), dst;
      for (size_t i = 0; i < total; ++i) src[i] = (char)(i * 31 + (i >> 9));
      auto rd = [&](uint64_t off, void *b, size_t n) -> int64_t {
        if (n > 10007) n = 10007; // short reads
        std::memcpy(b, src.data() + off, n);
        return (int64_t)n;
      };
      uint64_t last = 0;
      Copier ok([&](const void *p, size_t n) { dst.insert(dst.end(), (const char *)p, (const char *)p + n); return true; },
                [&](uint64_t w) { assert(w > last); last = w; }, block, 4);
      assert(ok.run(total, rd) == Result::Ok && dst == src && last == total);

      size_t n2 = 0;
      Copier full([&](const void *, size_t) { return ++n2 < 2; }, [](uint64_t) {}, block, 4);
      assert(full.run(total, rd) == (total > block ? Result::WriteFailed : Result::Ok));

      Copier bad([&](const void *, size_t) { return true; }, [](uint64_t) {}, block, 4);
      auto cut = [&](uint64_t off, void *b, size_t n) -> int64_t { return off >= total / 2 ? -1 : rd(off, b, n); };
      assert(bad.run(total, cut) == Result::ReadFailed && bad.written() < total);
    }
  }
  { // reads and writes overlap
    g_failThreadCreate = false;
    auto nap = [] { std::this_thread::sleep_for(std::chrono::milliseconds(20)); };
    Copier c([&](const void *, size_t) { nap(); return true; }, [](uint64_t) {}, block, 4);
    auto t0 = std::chrono::steady_clock::now();
    assert(c.run(block * 30, [&](uint64_t, void *, size_t n) -> int64_t { nap(); return (int64_t)n; }) == Result::Ok);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("30 blocks, 20 ms read + 20 ms write each: %lld ms (serial would be 1200+)\n", (long long)ms);
    assert(ms < 1100);
  }
  std::puts("transfer: PASS");
}
