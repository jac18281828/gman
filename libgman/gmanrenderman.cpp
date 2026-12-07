/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

// LJL - Feb 2001 - Complete rewrite for libgmanrib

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

#include <cstdint>
#include <string>

#include "gmaninlineparse.h"
#include "gmanrenderman.h"
#include "ri.h"

GMANRenderMan::GMANRenderMan() : colorNComps(3), lastObjectHandle(0), lastLightHandle(0) {
  Steps a = {RI_BEZIERSTEP, RI_BEZIERSTEP};
  colorNComps = 3;
  steps.push(a);
}

GMANRenderMan::~GMANRenderMan() = default;

// The five pixel filters live in gmanfilters.cpp and the five RtBasis
// globals in gmanbasis.cpp. Defining them here too is why linking both
// libraries was always broken.

RtVoid RiProcDelayedReadArchive(RtPointer /*data*/, RtFloat /*detail*/) {}
RtVoid RiProcRunProgram(RtPointer /*data*/, RtFloat /*detail*/) {}
RtVoid RiProcDynamicLoad(RtPointer /*data*/, RtFloat /*detail*/) {}

// *********************************************************************
// ******* ******* ******* STEPS STACK FUNCTIONS ******* ******* *******
// *********************************************************************
RtVoid GMANRenderMan::push() { steps.push(steps.top()); }
RtVoid GMANRenderMan::pop() {
  if (steps.size() == 0) {
    return;
  }
  steps.pop();
}

// ********************************************************************
// ******* ******* ******* RIB OUTPUT FUNCTIONS ******* ******* *******
// ********************************************************************
RtToken GMANRenderMan::Declare(const char* name, const char* declaration) {
  gman::InlineParse ip;
  std::string a(name);
  std::string b(declaration);

  b += " ";
  b += a;
  ip.parse(b);
  dictionary.addToken(ip.getIdentifier(), ip.getClass(), ip.getType(), ip.getQuantity(), false);

  return const_cast<RtToken>(name);
}
RtObjectHandle GMANRenderMan::ObjectBegin() {
  RtInt t = lastObjectHandle;
  lastObjectHandle += 1;

  return reinterpret_cast<RtObjectHandle>(static_cast<std::uintptr_t>(t));
}

// ******************************************************************
// ******* ******* ******* ADDITIONAL OPTIONS ******* ******* *******
// ******************************************************************
RtVoid GMANRenderMan::ColorSamples(RtInt n) { colorNComps = n; }
RtInt GMANRenderMan::colorSampleCount() const { return colorNComps; }

// ******************************************************************
// ******* ******* ******* SHADING ATTRIBUTES ******* ******* *******
// ******************************************************************
RtLightHandle GMANRenderMan::LightSource() {
  RtInt t = lastLightHandle;
  lastLightHandle += 1;
  return reinterpret_cast<RtLightHandle>(static_cast<std::uintptr_t>(t));
}
RtLightHandle GMANRenderMan::AreaLightSource() {
  RtInt t = lastLightHandle;
  lastLightHandle += 1;
  return reinterpret_cast<RtLightHandle>(static_cast<std::uintptr_t>(t));
}

// *******************************************************************
// ******* ******* ******* GEOMETRY ATTRIBUTES ******* ******* *******
// *******************************************************************
RtVoid GMANRenderMan::Basis(RtInt ustep, RtInt vstep) {
  steps.top().uStep = ustep;
  steps.top().vStep = vstep;
}
