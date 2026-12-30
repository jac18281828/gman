/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*--------------------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  --------------------------------------------------------------------
  2000/10/19  First release
  2000/11     Moved Stacks from gmanrenderman here.
              Changed allowed(), and added partial support for motion.
  --------------------------------------------------------------------
  This class store everything related with the graphic state.
  It manage motion, and check that Ri commands appear in the
  right begin-end block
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

#include <format>
#include <string>
#include <vector>

#include "gmanerror.h"
#include "gmangraphicstate.h"
#include "gmanmatrix4.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "ri.h"

// OPTIONS
GMANGraphicState::CommandIdentity GMANGraphicState::cmdFormat = {"Format", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdFrameAspectRatio = {"FrameAspectRatio", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdScreenWindow = {"ScreenWindow", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCropWindow = {"CropWindow", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdProjection = {"Projection", B | F | M, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdClipping = {"Clipping", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDepthOfField = {"DepthOfField", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdShutter = {"Shutter", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPixelVariance = {"PixelVariance", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPixelSamples = {"PixelSamples", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPixelFilter = {"PixelFilter", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdExposure = {"Exposure", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdImager = {"Imager", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdQuantize = {"Quantize", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDisplay = {"Display", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdHider = {"Hider", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdColorSamples = {"ColorSamples", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdRelativeDetail = {"RelativeDetail", B | F, 0, 0, 0};

// ATTRIBUTES
GMANGraphicState::CommandIdentity GMANGraphicState::cmdColor = {"Color", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdOpacity = {"Opacity", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTextureCoordinates = {"TextureCoordinates",
                                                                             B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdLightSource = {"LightSource", B | F | W | A | T | S | M, 1, 0,
                                                                      0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdAreaLightSource = {"AreaLightSource", B | F | W | A | T | S | M,
                                                                          1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdIlluminate = {"Illuminate", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdSurface = {"Surface", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdAtmosphere = {"Atmosphere", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDisplacement = {"Displacement", B | F | W | A | T | S | M, 1, 0,
                                                                       0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdInterior = {"Interior", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdExterior = {"Exterior", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdShadingRate = {"ShadingRate", B | F | W | A | T | S | M, 1, 0,
                                                                      0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdShadingInterpolation = {"ShadingInterpolation",
                                                                               B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMatte = {"Matte", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdBound = {"Bound", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDetail = {"Detail", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDetailRange = {"DetailRange", B | F | W | A | T | S | M, 1, 0,
                                                                      0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdGeometricApproximation = {"GeometricApproximation",
                                                                                 B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdOrientation = {"Orientation", B | F | W | A | T | S | M, 1, 0,
                                                                      0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdReverseOrientation = {"ReverseOrientation",
                                                                             B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdSides = {"Sides", B | F | W | A | T | S | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdBasis = {"Basis", B | F | W | A | T | S | M, 1, 0, 0};

// TRANSFORMS
GMANGraphicState::CommandIdentity GMANGraphicState::cmdIdentity = {"Identity", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTransform = {"Transform", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdConcatTransform = {"ConcatTransform", B | F | W | A | T | S | M,
                                                                          0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPerspective = {"Perspective", B | F | W | A | T | S | M, 0, 1,
                                                                      0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTranslate = {"Translate", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdRotate = {"Rotate", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdScale = {"Scale", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdSkew = {"Skew", B | F | W | A | T | S | M, 0, 1, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCoordinateSystem = {"CoordinateSystem", B | F | W | A | T | S, 0,
                                                                           0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCoordSysTransform = {"CoordSysTransform", B | F | W | A | T | S,
                                                                            0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTransformPoints = {"TransformPoints", B | F | W | A | T | S, 0,
                                                                          0, 0};

// PRIMITIVES
GMANGraphicState::CommandIdentity GMANGraphicState::cmdPolygon = {"Polygon", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdGeneralPolygon = {"GeneralPolygon", W | A | T | S | O | M, 0, 0,
                                                                         1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPointsPolygons = {"PointsPolygons", W | A | T | S | O | M, 0, 0,
                                                                         1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPointsGeneralPolygons = {"PointsGeneralPolygons",
                                                                                W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPatch = {"Patch", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPatchMesh = {"PatchMesh", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdNuPatch = {"NuPatch", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTrimCurve = {"TrimCurve", W | A | T | S | O | M, 1, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdSphere = {"Sphere", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCone = {"Cone", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCylinder = {"Cylinder", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdHyperboloid = {"Hyperboloid", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdParaboloid = {"Paraboloid", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdDisk = {"Disk", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdTorus = {"Torus", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdBlobby = {"Blobby", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdCurves = {"Curves", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdPoints = {"Points", W | A | T | S | O | M, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdSubdivisionMesh = {"SubdivisionMesh", W | A | T | S | O | M, 0,
                                                                          0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdProcedural = {"Procedural", W | A | T | S | O, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdGeometry = {"Geometry", W | A | T | S | O, 0, 0, 1};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdObjectInstance = {"ObjectInstance", W | A | T | S, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMakeTexture = {"MakeTexture", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMakeBump = {"MakeBump", B | F, 0, 0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMakeLatLongEnvironment = {"MakeLatLongEnvironment", B | F, 0, 0,
                                                                                 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMakeCubeFaceEnvironment = {"MakeCubeFaceEnvironment", B | F, 0,
                                                                                  0, 0};

GMANGraphicState::CommandIdentity GMANGraphicState::cmdMakeShadow = {"MakeShadow", B | F, 0, 0, 0};

namespace {

char const* blockName(GMANGraphicState::CurrentState block) {
  switch (block) {
  case GMANGraphicState::F:
    return "Frame";
  case GMANGraphicState::W:
    return "World";
  case GMANGraphicState::A:
    return "Attribute";
  case GMANGraphicState::T:
    return "Transform";
  case GMANGraphicState::O:
    return "Object";
  case GMANGraphicState::S:
    return "Solid";
  case GMANGraphicState::M:
    return "Motion";
  case GMANGraphicState::B: // the outermost block has no begin request
    break;
  }
  return "";
}

} // namespace

GMANGraphicState::GMANGraphicState() : mm(std::vector<gman::Real>{0}) {
  nest.push(B);
  block = B;
  frame = 0;
  world = 0;
  attribute = 0;
  transform = 0;
  solid = 0;
  motion = 0;
  object = 0;

  attribsChangedFlag = false;
  transformChangedFlag = false;

  nbSamples = 0;
  motionIndex = 0;
  currentMC = 0;
  motionError = false;

  /* These stacks hold values, not pointers, so push() copies its argument and
   * the *(new X) originals were leaked immediately -- 1332 bytes per context,
   * which LeakSanitizer reports on the first RiBegin. Construct temporaries
   * instead; the stack contents are identical. */
  optionsStack.push(GMANOptions());
  attributesStack.push(GMANAttributes());
  transformStack.push(GMANTransform());
}
GMANOptions& GMANGraphicState::getOptions() { return optionsStack.top(); }
GMANOptions const& GMANGraphicState::getOptions() const { return optionsStack.top(); }
GMANAttributes& GMANGraphicState::getAttributes() { return attributesStack.top(); }
void GMANGraphicState::enterMode(CurrentState mode) {
  switch (mode) {
  case B: // the outermost block has no enter or leave request
    break;
  case F: // ** ENTER FRAME ** //
    allowed(B, "FrameBegin");
    if (frame == 1) {
      error("RiFrameBegin cannot be nested");
    }
    frame = 1;
    push(F);

    optionsStack.push(optionsStack.top());
    attributesStack.push(attributesStack.top());
    transformStack.push(transformStack.top());
    break;

  case W: // ** ENTER WORLD ** //
    allowed(B | F, "WorldBegin");
    if (world == 1) {
      error("RiWorldBegin cannot be nested");
    }
    world = 1;
    push(W);

    attributesStack.push(attributesStack.top());
    transformStack.push(transformStack.top());
    break;

  case A: // ** ENTER ATTRIBUTE ** //
    allowed(B | F | W | A | T | S, "AttributeBegin");
    attribute += 1;
    push(A);

    attributesStack.push(attributesStack.top());
    transformStack.push(transformStack.top());
    break;

  case T: // ** ENTER TRANSFORM ** //
    allowed(B | F | W | A | T | S, "TransformBegin");
    transform += 1;
    push(T);

    transformStack.push(transformStack.top());
    break;

  case O: // ** ENTER OBJECT ** //
    allowed(B | F | W | S, "ObjectBegin");
    if (object == 1) {
      error("RiObjectBegin cannot be nested");
    }
    object = 1;
    push(O);
    break;

  case S: // ** ENTER SOLID ** //
    allowed(W | S, "SolidBegin");
    solid += 1;
    push(S);

    attributesStack.push(attributesStack.top());
    transformStack.push(transformStack.top());
    break;

  case M: // ** ENTER MOTION ** //
    GMANError error(RIE_BUG, RIE_SEVERE, "Internal error: use of entermode(int) for a motion block");
    throw error;
  }
}
void GMANGraphicState::enterMotion(int n, RtFloat* s) {
  allowed(B | F | W | A | T | S, "MotionBegin");
  if (motion == 1) {
    error("RiMotionBegin cannot be nested");
  }
  motion = 1;
  push(M);

  nbSamples = n;
  samples.resize(n);
  for (int i = 0; i < n; i++)
    samples[i] = s[i];
  motionIndex = 0;
  motionError = false;
}

void GMANGraphicState::leaveMode(CurrentState mode) {
  auto i = nest.top();
  switch (mode) {
  case B: // the outermost block has no enter or leave request
    break;
  case F: // ** LEAVE FRAME ** //
    if (frame == 0) {
      error("RiFrameBegin not called");
    }
    overlap(F, i);
    frame = 0;
    pop();

    optionsStack.pop();
    attributesStack.pop();
    transformStack.pop();
    break;

  case W: // ** LEAVE WORLD ** //
    if (world == 0) {
      error("RiWorldBegin not called");
    }
    overlap(W, i);
    world = 0;
    pop();

    attributesStack.pop();
    transformStack.pop();
    break;

  case A: // ** LEAVE ATTRIBUTE ** //
    if (attribute == 0) {
      error("RiAttributeBegin not called");
    }
    overlap(A, i);
    attribute -= 1;
    pop();

    attributesStack.pop();
    transformStack.pop();
    break;

  case T: // ** LEAVE TRANSFORM ** //
    if (transform == 0) {
      error("RiTransformBegin not called");
    }
    overlap(T, i);
    transform -= 1;
    pop();

    transformStack.pop();
    break;

  case O: // ** LEAVE OBJECT ** //
    if (object == 0) {
      error("RiObjectBegin not called");
    }
    object = 0;
    pop();
    overlap(O, i);
    break;

  case S: // ** LEAVE SOLID ** //
    if (solid == 0) {
      error("RiSolidBegin not called");
    }
    overlap(S, i);
    solid -= 1;
    pop();

    attributesStack.pop();
    transformStack.pop();
    break;

  case M: // ** LEAVE MOTION ** //
    if (motion == 0) {
      error("RiMotionBegin not called");
    }
    overlap(M, i);
    motion = 0;
    pop();

    nbSamples = 0;
    samples.resize(0);
    break;
  }
}

bool GMANGraphicState::allowed(CommandIdentity& cid) {
  const auto inAllowedBlock = (block & cid.allowedBlocks) != 0;
  const auto inWorld = world != 0;
  if (!inAllowedBlock || (cid.isPrimitive && !inWorld)) {
    const auto message = std::format("{}; the request is ignored.", ignoredReason(cid));
    auto r = GMANError(RIE_ILLSTATE, RIE_WARNING, message.c_str());
    GMANHandleError(r);
    return false;
  }
  if (cid.isAttribute == true)
    attribsChangedFlag = true;
  if (cid.isTransform == true)
    transformChangedFlag = true;
  if (cid.isPrimitive == true) {
    attribsChangedFlag = false;
    transformChangedFlag = false;
  };

  if (motion == 1) {
    if (motionIndex == 0) {
      currentMC = &cid;
    } else if (&cid != currentMC) {
      motionError = true;
      auto error = GMANError(RIE_BADMOTION, RIE_WARNING, "Commands must be the same in a Motion Block");
      throw error;
    }
  }
  return true;
}
void GMANGraphicState::allowed(int mode, char const* request) {
  if ((block & mode) == 0) {
    const auto message = std::format("{}.", misplacement(request, mode));
    auto r = GMANError(RIE_ILLSTATE, RIE_WARNING, message.c_str());
    throw r;
  }
}
std::string GMANGraphicState::misplacement(char const* request, int allowedBlocks) const {
  if (world == 0 && (allowedBlocks & B) == 0) {
    return std::format("{} is outside WorldBegin and WorldEnd", request);
  }
  return std::format("{0} belongs outside {1}Begin and {1}End", request, blockName(block));
}
std::string GMANGraphicState::ignoredReason(CommandIdentity const& cid) const {
  if (world != 0 && (cid.allowedBlocks & W) == 0) {
    return std::format("{} belongs before WorldBegin", cid.name);
  }
  return misplacement(cid.name, cid.allowedBlocks);
}
void GMANGraphicState::push(CurrentState mode) {
  nest.push(mode);
  block = mode;
}
void GMANGraphicState::pop() {
  if (nest.size() == 0)
    return;
  nest.pop();
  block = nest.top();
}
void GMANGraphicState::overlap(CurrentState mode, CurrentState current) {
  if (mode != current) {
    error("Blocks cannot overlap");
  }
}
void GMANGraphicState::error(const char* message) {
  auto error = GMANError(RIE_NESTING, RIE_SEVERE, message);
  throw error;
}

bool GMANGraphicState::sameAttribs() { return !attribsChangedFlag; }

bool GMANGraphicState::sameTransform() { return !transformChangedFlag; }

const GMANTransform& GMANGraphicState::getTransform() const { return transformStack.top(); }

void GMANGraphicState::setTransform(GMANMatrix4& m) {
  if (motion == 1) { // in motion
    if (motionIndex == 0) {
      auto mm2 = GMANMovingMatrix(samples);
      mm = mm2;
    } else if (motionIndex == nbSamples) {
      auto error = GMANError(RIE_BADMOTION, RIE_WARNING, "Too many Transforms in Motion Block");
      throw error;
    }
    mm.get(motionIndex) = m;
    motionIndex += 1;
    if (motionIndex == nbSamples) {
      if (motionError == true)
        return;
      auto a = GMANTransform(mm);
      transformStack.top() = a;
    }
  } else { // not in motion
    auto a = GMANOneMatrix(m);
    auto b = GMANTransform(a);
    transformStack.top() = b;
  }
}
namespace {

// Folds a local transform ahead of the accumulated CTM: CTM_new = Local .
// CTM_old (row-vector convention, p * M). RiWorldBegin does not reset the
// CTM, so folding in CTM_old . Local instead would apply Local after
// everything already accumulated rather than before it. GMANTransform's
// copy assignment deep-copies storage, so the stack top ends up owning
// exactly one live GMANMatrixStorage either way.
void foldLocalAhead(GMANTransform& local, GMANGraphicState::TransformStack& transformStack) {
  local.concat(transformStack.top());
  transformStack.top() = local;
}

} // namespace

void GMANGraphicState::buildTransform(GMANMatrix4 const& m) {
  if (motion == 1) { // in motion
    if (motionIndex == 0) {
      auto mm2 = GMANMovingMatrix(samples);
      mm = mm2;
    } else if (motionIndex == nbSamples) {
      auto error = GMANError(RIE_BADMOTION, RIE_WARNING, "Too many Transforms in Motion Block");
      throw error;
    }
    mm.get(motionIndex) = m;
    motionIndex += 1;
    if (motionIndex == nbSamples) {
      if (motionError == true)
        return;
      auto a = GMANTransform(mm);
      foldLocalAhead(a, transformStack);
    }
  } else { // not in motion
    auto a = GMANOneMatrix(m);
    auto b = GMANTransform(a);
    foldLocalAhead(b, transformStack);
  }
}
