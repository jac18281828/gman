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

#pragma once

namespace gman {

// On Windows the C runtime opens stdout and stderr in text mode, which writes every LF as CR LF. The call puts both in
// binary mode, so every platform writes the same bytes. A stream with no file descriptor stays as it is. On every other
// platform the call does nothing. CMake compiles exactly one of gmanstdiowin32.cpp and gmanstdioposix.cpp into the gman
// executable.
void writeLineFeedsOnly();

} // namespace gman
