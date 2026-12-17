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
 * Sets and unsets environment variables of the running process. The
 * environment of a child started through runGman (tests/rungman.h) carries
 * the change.
 *
 * setEnvironment(name, value) replaces any earlier value of name.
 * unsetEnvironment(name) removes name. A Windows variable cannot have an
 * empty value, so there setEnvironment(name, "") removes name as well.
 */

#pragma once

#include <cstdlib>

#ifdef _WIN32

inline void setEnvironment(char const* name, char const* value) { _putenv_s(name, value); }

inline void unsetEnvironment(char const* name) { _putenv_s(name, ""); }

#else

inline void setEnvironment(char const* name, char const* value) { setenv(name, value, 1); }

inline void unsetEnvironment(char const* name) { unsetenv(name); }

#endif
