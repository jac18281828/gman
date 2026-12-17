/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * Redirects the process's stdout to a file at the file-descriptor level.
 * Everything written to descriptor 1 while a GMANRedirectStdout lives, by
 * C stdio, by C++ streams or by gman's libraries, lands in the file. The
 * constructor flushes C stdio before the switch and the destructor flushes
 * it before restoring the original stdout.
 *
 * active() is false when the file cannot be opened or stdout cannot be
 * duplicated; stdout is then left as it was.
 */

#pragma once

#include <cstdio>

#ifdef _WIN32

#include <io.h>

namespace gmanredirectdetail {

inline int descriptorOf(std::FILE* stream) { return _fileno(stream); }
inline int duplicateDescriptor(int descriptor) { return _dup(descriptor); }
inline void duplicateOnto(int source, int target) { _dup2(source, target); }
inline void closeDescriptor(int descriptor) { _close(descriptor); }

} // namespace gmanredirectdetail

#else

#include <unistd.h>

namespace gmanredirectdetail {

inline int descriptorOf(std::FILE* stream) { return fileno(stream); }
inline int duplicateDescriptor(int descriptor) { return dup(descriptor); }
inline void duplicateOnto(int source, int target) { dup2(source, target); }
inline void closeDescriptor(int descriptor) { close(descriptor); }

} // namespace gmanredirectdetail

#endif

class GMANRedirectStdout {
public:
  explicit GMANRedirectStdout(char const* path) {
    using namespace gmanredirectdetail;
    std::fflush(stdout);
    auto* const file = std::fopen(path, "wb");
    if (file == nullptr) {
      return;
    }
    saved = duplicateDescriptor(descriptorOf(stdout));
    if (saved >= 0) {
      duplicateOnto(descriptorOf(file), descriptorOf(stdout));
    }
    std::fclose(file);
  }

  ~GMANRedirectStdout() {
    using namespace gmanredirectdetail;
    if (saved < 0) {
      return;
    }
    std::fflush(stdout);
    duplicateOnto(saved, descriptorOf(stdout));
    closeDescriptor(saved);
  }

  GMANRedirectStdout(GMANRedirectStdout const&) = delete;
  GMANRedirectStdout& operator=(GMANRedirectStdout const&) = delete;
  GMANRedirectStdout(GMANRedirectStdout&&) = delete;
  GMANRedirectStdout& operator=(GMANRedirectStdout&&) = delete;

  bool active() const { return saved >= 0; }

private:
  int saved = -1;
};
