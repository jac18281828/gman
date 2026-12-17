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

#pragma once

#include <functional>
#include <memory>

#include "gman/export.h"
#include "ri.h"

namespace gman {

/*
 * GMAN parallelism
 *
 * One seam: parallelFor runs a body once per index, spread over a
 * bounded set of workers, and returns only once every body has returned.
 * Each worker takes the next unclaimed index when it finishes its last,
 * so a slow body delays only itself: the other workers carry on with the
 * remaining indices. A worker may therefore run no index, or most of
 * them. A caller partitions its own state by worker index -- each
 * worker's indices run on one thread, one at a time, so state a worker
 * owns outright needs no lock. State that workers share must already be
 * read-only for the call. Two kinds are exceptions: logging, and state
 * guarded by a gman::Mutex. parallelWorkers reports the worker count a
 * call with the same arguments would use, so a caller sizes its
 * per-worker state by it before making the call; state no worker
 * touched stays as the caller left it.
 *
 * A body that throws requests every worker to stop before starting
 * another index; once every worker has returned, the first exception
 * caught is rethrown on the calling thread.
 */

// The worker count a parallelFor call with the same arguments uses.
// workers <= 0 means the hardware's reported concurrency, floored at 1 if
// that reports 0; the result is at most count. count <= 0 returns 0.
GMAN_EXPORT RtInt parallelWorkers(RtInt count, RtInt workers = 0);

// Runs body(index, worker) exactly once for each index in [0, count), in
// unspecified order. worker lies in [0, parallelWorkers(count,
// workers)); every body sharing a worker index runs on the same thread,
// one at a time. count <= 0 calls nothing. When parallelWorkers
// reports one worker, every body runs inline on the calling thread as
// worker 0 and no thread is created.
GMAN_EXPORT void parallelFor(RtInt count, std::function<void(RtInt index, RtInt worker)> const& body,
                             RtInt workers = 0);

// As above, and calls onIndexDone(done) once after each body returns
// normally, with done the number of indices finished so far: the calls see
// 1, 2, ... in order. Calls never overlap, and a call may run on any
// worker's thread. A body that throws produces no call for its index, and
// an exception from onIndexDone stops the call as a body's does. An empty
// onIndexDone behaves as the overload above.
GMAN_EXPORT void parallelFor(RtInt count, std::function<void(RtInt index, RtInt worker)> const& body, RtInt workers,
                             std::function<void(RtInt done)> const& onIndexDone);

// A reader-writer lock for state that the workers of a parallelFor call share
// and write. A MutexLock locks it exclusively. Any number of SharedMutexLocks
// lock it together while no MutexLock does. Neither copyable nor movable.
class GMAN_EXPORT Mutex {
public:
  Mutex();
  ~Mutex();

  Mutex(Mutex const&) = delete;
  Mutex& operator=(Mutex const&) = delete;
  Mutex(Mutex&&) = delete;
  Mutex& operator=(Mutex&&) = delete;

private:
  friend class MutexLock;
  friend class SharedMutexLock;

  struct Impl;
  std::unique_ptr<Impl> impl;
};

// Constructing a MutexLock on a Mutex blocks until the Mutex is free, then
// locks it exclusively. Destroying the MutexLock unlocks it, on a return and
// on an exception alike. Locking a Mutex twice on one thread deadlocks.
// Neither copyable nor movable.
class GMAN_EXPORT MutexLock {
public:
  explicit MutexLock(Mutex& toLock);
  ~MutexLock();

  MutexLock(MutexLock const&) = delete;
  MutexLock& operator=(MutexLock const&) = delete;
  MutexLock(MutexLock&&) = delete;
  MutexLock& operator=(MutexLock&&) = delete;

private:
  Mutex& mutex;
};

// Constructing a SharedMutexLock on a Mutex blocks until no MutexLock locks
// the Mutex, then locks it shared. Destroying the SharedMutexLock unlocks it,
// on a return and on an exception alike. Locking a Mutex shared while the
// same thread has it locked exclusively deadlocks. Neither copyable nor
// movable.
class GMAN_EXPORT SharedMutexLock {
public:
  explicit SharedMutexLock(Mutex& toLock);
  ~SharedMutexLock();

  SharedMutexLock(SharedMutexLock const&) = delete;
  SharedMutexLock& operator=(SharedMutexLock const&) = delete;
  SharedMutexLock(SharedMutexLock&&) = delete;
  SharedMutexLock& operator=(SharedMutexLock&&) = delete;

private:
  Mutex& mutex;
};

} // namespace gman
