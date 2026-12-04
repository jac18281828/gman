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
 * Ambient light scales by Ka in both renderers. The ambient sphere of
 * exposureambient_test.cpp with Ka 0.25 reads Ka * Cs * L = 0.1 in the
 * RenderMan Interface's matte: Ci = Os * Cs * (Ka * ambient() + Kd *
 * diffuse(Nf)). The ray tracer reads 0.1. The path tracer's dome reads
 * Kd * Cs * L = 0.4, since a Lambert lobe carries no Ka, so this test pins
 * that defect: it asserts the wanted 0.1 and is registered WILL_FAIL until
 * the dome honours Ka.
 */

#include "check.h"
#include "exposurescene.h"

int main() {
  checkAmbientSphere(0.25f, 0.1, "ambient sphere, Ka 0.25");

  return checkSummary("both renderers read Ka * Cs * L on a sphere lit by an ambientlight when Ka is 0.25");
}
