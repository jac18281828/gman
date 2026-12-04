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
 * Ambient light reads the same in both renderers. A sphere seen from
 * outside, matte with Ka 1 and Kd 1 and Cs 0.5, lit only by an ambientlight
 * of radiance 0.8, reads Cs * L = 0.4 on every pixel it covers entirely. The
 * ray tracer adds Ka * Cs * L; the path tracer turns the light into a uniform
 * dome that every escaping scattered path reads, and every ray scattered
 * from a convex sphere escapes, so its estimate has no variance. Silhouette
 * pixels mix in the black background and are left out.
 */

#include "check.h"
#include "exposurescene.h"

int main() {
  checkAmbientSphere(1.0f, 0.4, "ambient sphere, Ka 1");

  return checkSummary("both renderers read Cs * L on a sphere lit by an ambientlight when Ka is 1");
}
