/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  2000/08/06 First release
  ----------------------------------------------------------
  RenderMan graphic state attributes.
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

#include <memory>
#include <optional>
#include <string>

#include "gman/export.h"
#include "gmanbasis.h"
#include "gmanbbox.h"
#include "gmancolor.h"
#include "gmandisplacementshader.h"
#include "gmanlightsourcemgr.h"
#include "gmanloadableshader.h"
#include "gmanmatrix4.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "gmantrimcurve.h"
#include "gmanvolumeshader.h"
#include "ri.h"

struct GMANTextureCoordinates {
  gman::Real s1, t1, s2, t2;
  gman::Real s3, t3, s4, t4;
};

struct GMANDetailRange {
  gman::Real minVisible;
  gman::Real lowerTransition;
  gman::Real upperTransition;
  gman::Real maxVisible;
};

struct GMANGeometricApproximation {
  RtToken type;
  gman::Real value;
};

class GMAN_EXPORT GMANAttributes {
private:
  /* SHADING ATTRIBUTES */
  gman::Real color[3];
  gman::Real opacity[3];

  GMANTextureCoordinates textureCoordinates;
  GMANLightList lightList;

  // The handle RiAreaLightSourceV most recently registered on this frame,
  // 0 when none is pending. A plain RtLightHandle, not a shader module:
  // "arealight" is a built-in name RiAreaLightSourceV matches directly,
  // carrying no loadable shader of its own. Living here gives it RISpec's
  // "up to the next AttributeEnd" scoping for free, through the same
  // attribute-stack copy on AttributeBegin and pop on AttributeEnd every
  // other member here relies on.
  RtLightHandle pendingAreaLight = 0;

  // Shared, not deep-copied: a loaded module is immutable once dlopen'd, and
  // AttributeBegin/AttributeEnd (GMANGraphicState::attributesStack.push
  // (attributesStack.top())) copies GMANAttributes on every block entry --
  // deep-copying would re-dlopen on every block even when no shader
  // changes inside it. A shared_ptr also makes the block's own semantics
  // free: reassigning a block-local shared_ptr (RiSurface inside
  // AttributeBegin) leaves the parent's copy untouched, and AttributeEnd
  // discards it along with the rest of the popped GMANAttributes.
  std::shared_ptr<GMANLoadableShader> surfaceModule;
  std::shared_ptr<GMANSurfaceShader const> surface;

  // The CTM at the RiSurface call, at shutter time 0, and its inverse, which
  // is empty when the CTM has none. Both are the identity until a RiSurface
  // call records them.
  GMANMatrix4 shaderToCamera;
  std::optional<GMANMatrix4> cameraToShader = GMANMatrix4();

  std::shared_ptr<GMANLoadableShader> atmosphereModule;
  GMANVolumeShader* atmosphere;

  std::shared_ptr<GMANLoadableShader> interiorModule;
  GMANVolumeShader* interior;

  std::shared_ptr<GMANLoadableShader> exteriorModule;
  GMANVolumeShader* exterior;

  std::shared_ptr<GMANLoadableShader> displacementModule;
  GMANDisplacementShader* displacement;

  // The CTM at the RiDisplacement call, at shutter time 0, and its inverse,
  // which is empty when the CTM has none. Both are the identity until a
  // RiDisplacement call records them.
  GMANMatrix4 displacementToCamera;
  std::optional<GMANMatrix4> cameraToDisplacement = GMANMatrix4();

  gman::Real shadingRate;
  RtToken shadingInterpolation;
  bool matte;

  /* GEOMETRY ATTRIBUTES */
  GMANBBox bound = GMANBBox::unbounded();
  GMANBBox detail = GMANBBox::unbounded();
  GMANDetailRange detailRange;
  GMANGeometricApproximation geometricApproximation;
  RtToken orientation;
  int sides;
  GMANTrimCurve trimCurves;
  GMANBasis uvBasis;
  GMANBasis objectBasis;
  bool objectFlag;

public:
  GMANAttributes();
  ~GMANAttributes();

  /* SHADING ATTRIBUTES */
  void setColor(RtColor c);
  void setOpacity(RtColor o);
  GMANColor getColor() const { return GMANColor(color[0], color[1], color[2]); };
  GMANColor getOpacity() const { return GMANColor(opacity[0], opacity[1], opacity[2]); };

  void setTextureCoordinates(gman::Real s1, gman::Real t1, gman::Real s2, gman::Real t2, gman::Real s3, gman::Real t3,
                             gman::Real s4, gman::Real t4);
  GMANTextureCoordinates const getTextureCoordinates() const { return textureCoordinates; };

  // RiLightSource
  void setIlluminate(RtLightHandle lh, RtBoolean onoff);
  const GMANLightList& getLightList() const { return lightList; };

  // RiAreaLightSource
  void setAreaLight(RtLightHandle lh) { pendingAreaLight = lh; }
  RtLightHandle getAreaLight() const { return pendingAreaLight; }

  /* SHADERS */
  // Records the identity as the surface's shader space.
  void setSurface(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures);
  // Records surfaceTransform, the CTM at the RiSurface call, as the surface's
  // shader space (RISpec 3.2 Sec 15.7).
  void setSurface(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures,
                  GMANTransform const& surfaceTransform);
  std::shared_ptr<GMANSurfaceShader const> getSurface(gman::Real /*time*/) const { return surface; };

  // The surface's shader space: the matrix to camera space and its inverse.
  GMANMatrix4 const& getShaderToCamera() const { return shaderToCamera; }
  std::optional<GMANMatrix4> const& getCameraToShader() const { return cameraToShader; }

  void setAtmosphere(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures);
  const GMANVolumeShader* getAtmosphere(gman::Real /*time*/) const { return atmosphere; };

  void setInterior(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures);
  const GMANVolumeShader* getInterior(gman::Real /*time*/) const { return interior; };

  void setExterior(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures);
  const GMANVolumeShader* getExterior(gman::Real /*time*/) const { return exterior; };

  // Records displacementTransform, the CTM at the RiDisplacement call, as the
  // displacement's shader space (RISpec 3.2 Sec 15.7).
  void setDisplacement(std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures,
                       GMANTransform const& displacementTransform);
  const GMANDisplacementShader* getDisplacement(gman::Real /*time*/) const { return displacement; };

  // The displacement's shader space: the matrix to camera space and its
  // inverse.
  GMANMatrix4 const& getDisplacementToCamera() const { return displacementToCamera; }
  std::optional<GMANMatrix4> const& getCameraToDisplacement() const { return cameraToDisplacement; }

  void setShadingRate(gman::Real sz);
  gman::Real getShadingRate() const { return shadingRate; };

  void setShadingInterpolation(RtToken si);
  RtToken getShadingInterpolation() const { return shadingInterpolation; };

  void setMatte(RtBoolean on);
  bool getMatte() const { return matte; };

  /* GEOMETRY ATTRIBUTES */
  void setBound(RtBound b);
  GMANBBox const getBound(gman::Real /*time*/) const { return bound; };

  void setDetail(RtBound d);
  GMANBBox const getDetail(gman::Real /*time*/) const { return detail; };

  void setDetailRange(gman::Real minv, gman::Real lt, gman::Real up, gman::Real maxv);
  GMANDetailRange const getDetailRange() const { return detailRange; };

  void setGeometricApproximation(RtToken ga, gman::Real v);
  GMANGeometricApproximation const getGeometricApproximation() const { return geometricApproximation; };

  void setOrientation(RtToken o);
  RtToken getOrientation() const { return orientation; };

  void toggleOrientation();

  void setSides(int n);
  int getSides() const { return sides; };

  void setTrimCurves(GMANTrimCurve const& tc);
  GMANTrimCurve const getTrimCurves() const { return trimCurves; };

  void setUVBasis(RtBasis u, int ustep, RtBasis v, int vstep);

  void setObjectBasis(GMANBasis* b);
  void clearObjectFlag();
  GMANBasis const getUVBasis() const {
    if (objectFlag == true)
      return objectBasis;
    else
      return uvBasis;
  };
};

namespace gman {

// A parametric surface's four corner texture coordinates in the order (0,0),
// (1,0), (0,1), (1,1): attr's RiTextureCoordinates corners, overridden by pl's
// "st" (eight floats), then by its "s" and "t" (four floats each, each
// overriding only its own component).
GMAN_EXPORT GMANTextureCoordinates resolveParametricCorners(GMANParameterList const& pl, GMANAttributes const& attr);

} // namespace gman
