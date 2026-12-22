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
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

#include "gmanparallel.h"

namespace gman {

namespace {

constexpr int kNoIndexLeft = -1;

// Takes the next unclaimed index in [0, count), or kNoIndexLeft once all are
// claimed. The counter only advances while it is below count, so it is
// at most count and cannot overflow RtInt.
int claimIndex(std::atomic<int>& next, int count) {
  int index = next.load(std::memory_order_relaxed);
  while (index < count) {
    if (next.compare_exchange_weak(index, index + 1, std::memory_order_relaxed)) {
      return index;
    }
  }
  return kNoIndexLeft;
}

} // namespace

int parallelWorkers(int count, int workers) {
  if (count <= 0) {
    return 0;
  }

  int result = workers;
  if (result <= 0) {
    unsigned hardware = std::thread::hardware_concurrency();
    result = hardware == 0 ? 1 : static_cast<int>(hardware);
  }
  if (result > count) {
    result = count;
  }
  return result;
}

void parallelFor(int count, std::function<void(int, int)> const& body, int workers) {
  parallelFor(count, body, workers, std::function<void(int)>());
}

void parallelFor(int count, std::function<void(int, int)> const& body, int workers,
                 std::function<void(int)> const& onIndexDone) {
  if (count <= 0) {
    return;
  }

  const int numWorkers = parallelWorkers(count, workers);

  // One shared stop_source: any worker's exception stops every worker, not
  // only the one that threw.
  std::stop_source stopSource;
  std::atomic<int> nextIndex{0};
  std::mutex exceptionMutex;
  std::exception_ptr firstException;
  std::mutex doneMutex;
  int finished = 0;

  const auto reportDone = [&] {
    if (!onIndexDone) {
      return;
    }
    std::lock_guard<std::mutex> guard(doneMutex);
    ++finished;
    onIndexDone(finished);
  };

  auto runWorker = [&](int worker) {
    std::stop_token token = stopSource.get_token();
    while (!token.stop_requested()) {
      const int i = claimIndex(nextIndex, count);
      if (i == kNoIndexLeft) {
        break;
      }
      try {
        body(i, worker);
        reportDone();
      } catch (...) {
        std::lock_guard<std::mutex> guard(exceptionMutex);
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
    for (int w = 1; w < numWorkers; ++w) {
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
