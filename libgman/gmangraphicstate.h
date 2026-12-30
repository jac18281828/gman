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

#pragma once

#include <stack>
#include <string>
#include <vector>

#include "gmanattributes.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "ri.h"

class GMANGraphicState {
public:
  // public types
  typedef std::stack<GMANOptions> OptionsStack;
  typedef std::stack<GMANAttributes> AttributesStack;
  typedef std::stack<GMANTransform> TransformStack;

  /* Begin-End Blocks */

  typedef enum {
    B = 0x1,  /* BEGIN */
    F = 0x2,  /* FRAME */
    W = 0x4,  /* WORLD */
    A = 0x8,  /* ATTRIBUTE */
    T = 0x10, /* TRANSFORM */
    O = 0x20, /* OBJECT */
    S = 0x40, /* SOLID */
    M = 0x80  /* MOTION */
  } CurrentState;

  struct CommandIdentity {
    char const* name;
    int allowedBlocks;

    bool isAttribute;
    bool isTransform;
    bool isPrimitive;
  };

protected:
  // all of the command identities recognized by
  // the state machine

  static CommandIdentity cmdFormat;
  static CommandIdentity cmdFrameAspectRatio;
  static CommandIdentity cmdScreenWindow;
  static CommandIdentity cmdCropWindow;
  static CommandIdentity cmdProjection;
  static CommandIdentity cmdClipping;
  static CommandIdentity cmdDepthOfField;
  static CommandIdentity cmdShutter;
  static CommandIdentity cmdPixelVariance;
  static CommandIdentity cmdPixelSamples;
  static CommandIdentity cmdPixelFilter;
  static CommandIdentity cmdExposure;
  static CommandIdentity cmdImager;
  static CommandIdentity cmdQuantize;
  static CommandIdentity cmdDisplay;
  static CommandIdentity cmdHider;
  static CommandIdentity cmdColorSamples;
  static CommandIdentity cmdRelativeDetail;
  static CommandIdentity cmdColor;
  static CommandIdentity cmdOpacity;
  static CommandIdentity cmdTextureCoordinates;
  static CommandIdentity cmdLightSource;
  static CommandIdentity cmdAreaLightSource;
  static CommandIdentity cmdIlluminate;
  static CommandIdentity cmdSurface;
  static CommandIdentity cmdAtmosphere;
  static CommandIdentity cmdInterior;
  static CommandIdentity cmdExterior;
  static CommandIdentity cmdShadingRate;
  static CommandIdentity cmdShadingInterpolation;
  static CommandIdentity cmdMatte;
  static CommandIdentity cmdBound;
  static CommandIdentity cmdDetail;
  static CommandIdentity cmdDetailRange;
  static CommandIdentity cmdGeometricApproximation;
  static CommandIdentity cmdOrientation;
  static CommandIdentity cmdReverseOrientation;
  static CommandIdentity cmdSides;
  static CommandIdentity cmdIdentity;
  static CommandIdentity cmdTransform;
  static CommandIdentity cmdConcatTransform;
  static CommandIdentity cmdPerspective;
  static CommandIdentity cmdTranslate;
  static CommandIdentity cmdRotate;
  static CommandIdentity cmdScale;
  static CommandIdentity cmdSkew;
  static CommandIdentity cmdDisplacement;
  static CommandIdentity cmdCoordinateSystem;
  static CommandIdentity cmdCoordSysTransform;
  static CommandIdentity cmdTransformPoints;
  static CommandIdentity cmdPolygon;
  static CommandIdentity cmdGeneralPolygon;
  static CommandIdentity cmdPointsPolygons;
  static CommandIdentity cmdPointsGeneralPolygons;
  static CommandIdentity cmdBasis;
  static CommandIdentity cmdPatch;
  static CommandIdentity cmdPatchMesh;
  static CommandIdentity cmdNuPatch;
  static CommandIdentity cmdTrimCurve;
  static CommandIdentity cmdSphere;
  static CommandIdentity cmdCone;
  static CommandIdentity cmdCylinder;
  static CommandIdentity cmdHyperboloid;
  static CommandIdentity cmdParaboloid;
  static CommandIdentity cmdDisk;
  static CommandIdentity cmdTorus;
  static CommandIdentity cmdBlobby;
  static CommandIdentity cmdPoints;
  static CommandIdentity cmdCurves;
  static CommandIdentity cmdSubdivisionMesh;
  static CommandIdentity cmdProcedural;
  static CommandIdentity cmdGeometry;
  static CommandIdentity cmdObjectInstance;
  static CommandIdentity cmdMakeTexture;
  static CommandIdentity cmdMakeBump;
  static CommandIdentity cmdMakeLatLongEnvironment;
  static CommandIdentity cmdMakeCubeFaceEnvironment;
  static CommandIdentity cmdMakeShadow;

private:
  std::stack<CurrentState> nest;

  CurrentState block;

  int frame, world;
  int attribute, transform;
  int solid, motion, object;

  bool attribsChangedFlag;
  bool transformChangedFlag;

  /* Motion stuff */
  int nbSamples;
  std::vector<gman::Real> samples;
  int motionIndex;
  GMANMovingMatrix mm;

  CommandIdentity* currentMC;
  bool motionError;

  OptionsStack optionsStack;
  AttributesStack attributesStack;
  TransformStack transformStack;

  void push(CurrentState st);
  void pop();
  void overlap(CurrentState mode, CurrentState current);
  void error(const char* message);
  void allowed(int mode, char const* request);
  std::string misplacement(char const* request, int allowedBlocks) const;
  std::string ignoredReason(CommandIdentity const& cid) const;

public:
  GMANGraphicState();

  GMANOptions& getOptions();
  GMANOptions const& getOptions() const;
  GMANAttributes& getAttributes();
  const GMANTransform& getTransform() const;

  void enterMode(CurrentState m);
  void enterMotion(int n, RtFloat* s);
  void leaveMode(CurrentState m);

  // Returns whether the request may run. Issued outside the blocks it is legal
  // in, it reports RIE_ILLSTATE at RIE_WARNING through GMANHandleError, naming
  // the request and where it belongs, changes no state and returns false; the
  // caller ignores the request.
  bool allowed(CommandIdentity& cid);

  /* Attributes and transform state */
  bool sameAttribs();
  bool sameTransform();

  /* Motion block */
  void setTransform(GMANMatrix4& m);
  void buildTransform(GMANMatrix4 const& m);
};
