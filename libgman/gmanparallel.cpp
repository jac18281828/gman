/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
 */

/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
 */

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

#include "gmanparallel.h"
#include "ri.h"

namespace gman {

namespace {

constexpr RtInt kNoIndexLeft = -1;

// Takes the next unclaimed index in [0, count), or kNoIndexLeft once all are
// claimed. The counter only advances while it is below count, so it is
// at most count and cannot overflow RtInt.
RtInt claimIndex(std::atomic<RtInt>& next, RtInt count) {
  auto index = next.load(std::memory_order_relaxed);
  while (index < count) {
    if (next.compare_exchange_weak(index, index + 1, std::memory_order_relaxed)) {
      return index;
    }
  }
  return kNoIndexLeft;
}

} // namespace

struct Mutex::Impl {
  std::mutex mutex;
};

Mutex::Mutex() : impl(std::make_unique<Impl>()) {}

Mutex::~Mutex() = default;

MutexLock::MutexLock(Mutex& toLock) : mutex(toLock) { mutex.impl->mutex.lock(); }

MutexLock::~MutexLock() { mutex.impl->mutex.unlock(); }

RtInt parallelWorkers(RtInt count, RtInt workers) {
  if (count <= 0) {
    return 0;
  }

  auto result = workers;
  if (result <= 0) {
    auto hardware = std::thread::hardware_concurrency();
    result = hardware == 0 ? 1 : static_cast<RtInt>(hardware);
  }
  if (result > count) {
    result = count;
  }
  return result;
}

void parallelFor(RtInt count, std::function<void(RtInt, RtInt)> const& body, RtInt workers) {
  parallelFor(count, body, workers, std::function<void(RtInt)>());
}

void parallelFor(RtInt count, std::function<void(RtInt, RtInt)> const& body, RtInt workers,
                 std::function<void(RtInt)> const& onIndexDone) {
  if (count <= 0) {
    return;
  }

  const auto numWorkers = parallelWorkers(count, workers);

  // One shared stop_source: any worker's exception stops every worker, not
  // only the one that threw.
  std::stop_source stopSource;
  auto nextIndex = std::atomic<RtInt>{0};
  std::mutex exceptionMutex;
  std::exception_ptr firstException;
  std::mutex doneMutex;
  auto finished = RtInt{0};

  const auto reportDone = [&] {
    if (!onIndexDone) {
      return;
    }
    auto guard = std::lock_guard<std::mutex>(doneMutex);
    ++finished;
    onIndexDone(finished);
  };

  auto runWorker = [&](RtInt worker) {
    auto token = stopSource.get_token();
    while (!token.stop_requested()) {
      const auto i = claimIndex(nextIndex, count);
      if (i == kNoIndexLeft) {
        break;
      }
      try {
        body(i, worker);
        reportDone();
      } catch (...) {
        auto guard = std::lock_guard<std::mutex>(exceptionMutex);
        if (!firstException) {
          firstException = std::current_exception();
        }
        stopSource.request_stop();
        break;
      }
    }
  };

  if (numWorkers <= 1) {
    runWorker(0);
  } else {
    std::vector<std::jthread> threads;
    threads.reserve(numWorkers - 1);
    for (auto w = RtInt{1}; w < numWorkers; ++w) {
      threads.emplace_back([&runWorker, w] { runWorker(w); });
    }
    runWorker(0);
    for (auto& t : threads) {
      t.join();
    }
  }

  if (firstException) {
    std::rethrow_exception(firstException);
  }
}

} // namespace gman
