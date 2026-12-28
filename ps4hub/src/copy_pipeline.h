#pragma once
// Two-stage file copy: the calling thread reads while a helper thread writes,
// so a slow destination (internal HDD) and the source (USB) work in parallel
// instead of taking turns.
#include <pthread.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace CopyPipeline {

// Returns bytes read (> 0), or <= 0 on error.
using ReadFn = std::function<int64_t(uint64_t off, void *buf, size_t len)>;
using WriteFn = std::function<bool(const void *buf, size_t len)>;
using ProgressFn = std::function<void(uint64_t written)>;

enum class Result { Ok, ReadFailed, WriteFailed };

class Copier {
public:
  Copier(WriteFn write, ProgressFn progress, size_t blockSize, int blocks)
      : write_(std::move(write)), progress_(std::move(progress)),
        ring_((size_t)blocks) {
    for (auto &b : ring_)
      b.data.resize(blockSize);
    pthread_mutex_init(&m_, nullptr);
    pthread_cond_init(&cv_, nullptr);
  }
  ~Copier() {
    pthread_cond_destroy(&cv_);
    pthread_mutex_destroy(&m_);
  }
  Copier(const Copier &) = delete;
  Copier &operator=(const Copier &) = delete;

  Result run(uint64_t total, const ReadFn &read) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_t writer;
    const bool threaded =
        pthread_create(&writer, &attr, &Copier::entry, this) == 0;
    pthread_attr_destroy(&attr);

    bool readOk = true;
    uint64_t off = 0;
    while (off < total) {
      Block &b = ring_[head_ % ring_.size()];
      if (threaded && !waitForSpace())
        break; // writer failed
      size_t want = b.data.size();
      if (total - off < want)
        want = (size_t)(total - off);
      size_t have = 0;
      while (have < want) { // short reads are normal at extent borders
        int64_t got = read(off + have, b.data.data() + have, want - have);
        if (got <= 0) {
          readOk = false;
          break;
        }
        have += (size_t)got;
      }
      if (!readOk)
        break;
      b.used = have;
      off += have;
      if (threaded) {
        pthread_mutex_lock(&m_);
        ++head_;
        pthread_cond_broadcast(&cv_);
        pthread_mutex_unlock(&m_);
      } else if (!store(b)) { // no helper thread: plain read/write loop
        failed_ = true;
        break;
      }
    }

    if (threaded) {
      pthread_mutex_lock(&m_);
      closed_ = true;
      pthread_cond_broadcast(&cv_);
      pthread_mutex_unlock(&m_);
      pthread_join(writer, nullptr);
    }
    if (failed_)
      return Result::WriteFailed;
    return readOk ? Result::Ok : Result::ReadFailed;
  }

  uint64_t written() const { return written_; }

private:
  struct Block {
    std::vector<char> data;
    size_t used = 0;
  };

  bool store(const Block &b) {
    if (!write_(b.data.data(), b.used))
      return false;
    written_ += b.used;
    progress_(written_);
    return true;
  }

  bool waitForSpace() {
    pthread_mutex_lock(&m_);
    while (head_ - tail_ >= ring_.size() && !failed_)
      pthread_cond_wait(&cv_, &m_);
    bool ok = !failed_;
    pthread_mutex_unlock(&m_);
    return ok;
  }

  static void *entry(void *self) {
    static_cast<Copier *>(self)->drain();
    return nullptr;
  }

  void drain() {
    for (;;) {
      pthread_mutex_lock(&m_);
      while (head_ == tail_ && !closed_)
        pthread_cond_wait(&cv_, &m_);
      const bool empty = head_ == tail_;
      pthread_mutex_unlock(&m_);
      if (empty)
        return; // closed and fully drained
      const bool ok = store(ring_[tail_ % ring_.size()]);
      pthread_mutex_lock(&m_);
      if (ok)
        ++tail_;
      else
        failed_ = true;
      pthread_cond_broadcast(&cv_);
      pthread_mutex_unlock(&m_);
      if (!ok)
        return;
    }
  }

  WriteFn write_;
  ProgressFn progress_;
  std::vector<Block> ring_;
  pthread_mutex_t m_;
  pthread_cond_t cv_;
  size_t head_ = 0, tail_ = 0; // blocks produced / consumed
  bool closed_ = false, failed_ = false;
  uint64_t written_ = 0;
};

} // namespace CopyPipeline
