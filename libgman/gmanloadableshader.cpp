/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <memory>
#include <string>

#include "gmanasciicase.h"
#include "gmandisplacementshader.h"
#include "gmanerror.h"
#include "gmanimagershader.h"
#include "gmanlightsourceshader.h"
#include "gmanloadable.h"
#include "gmanloadableshader.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanvolumeshader.h"
#include "ri.h"

/*
 * RenderMan API GMANLoadableShader
 *
 */

const char* GMANLoadableShader::LoadShaderFncName = "GMANLoadShader";
char const* GMANLoadableShader::DestroyShaderFncName = "GMANDestroyShader";

// Resolves GMANLoadShader, then GMANDestroyShader, and only then calls
// GMANLoadShader: a plugin missing either symbol is refused before its own
// GMANLoadShader ever runs, since calling a single-instance GMANLoadShader
// through this signature and then destroying its static would be
// undefined behaviour.
GMANLoadableShader::GMANLoadableShader(char const* path, GMANParameterList const& parameters,
                                       gman::TextureRegistry& textures)
    : GMANShader(), GMANLoadable(path) {

  auto loadShader = (LoadShaderFnc)loadSymbol(LoadShaderFncName);

  if (loadShader == nullptr) {
    throw(GMANError(RIE_NOSHADER, RIE_SEVERE, "Loadable module missing shader."));
  }

  const auto destroyShader = reinterpret_cast<DestroyShaderFnc>(loadSymbol(DestroyShaderFncName));

  if (destroyShader == nullptr) {
    throw(GMANError(RIE_NOSHADER, RIE_SEVERE, "Loadable module missing GMANDestroyShader."));
  }

  const auto resolver = gman::TextureResolver(textures);
  auto* const built = loadShader(parameters, resolver);

  if (built == nullptr) {
    throw(GMANError(RIE_NOSHADER, RIE_SEVERE, "Loadable module missing shader."));
  }

  shader = {built, gman::Unload<GMANShader>(destroyShader, object)};
};

GMANShader::ShaderType GMANLoadableShader::getType() const

{
  if (!shader) {
    throw(GMANError(RIE_NOSHADER, RIE_SEVERE, "No shader available."));
  }
  return shader->getType();
}

GMANImagerShader* GMANLoadableShader::getImager() { return dynamic_cast<GMANImagerShader*>(shader.get()); }

GMANDisplacementShader* GMANLoadableShader::getDisplacement() {
  return dynamic_cast<GMANDisplacementShader*>(shader.get());
}

GMANLightSourceShader* GMANLoadableShader::getLightSource() {
  return dynamic_cast<GMANLightSourceShader*>(shader.get());
}

GMANSurfaceShader* GMANLoadableShader::getSurface() { return dynamic_cast<GMANSurfaceShader*>(shader.get()); }

GMANVolumeShader* GMANLoadableShader::getVolume() { return dynamic_cast<GMANVolumeShader*>(shader.get()); }

namespace gman {

namespace {

// The article-and-noun phrase for the wrong-type report, one per
// GMANShader::ShaderType.
std::string const& nounPhraseFor(GMANShader::ShaderType type) {
  static const auto surface = std::string("a surface");
  static const auto displacement = std::string("a displacement");
  static const auto volume = std::string("a volume");
  static const auto imager = std::string("an imager");
  static const auto lightSource = std::string("a light source");
  switch (type) {
  case GMANShader::SURFACE:
    return surface;
  case GMANShader::DISPLACEMENT:
    return displacement;
  case GMANShader::VOLUME:
    return volume;
  case GMANShader::IMAGER:
    return imager;
  case GMANShader::LIGHTSOURCE:
    return lightSource;
  }
  throw(GMANError(RIE_BUG, RIE_SEVERE, "Shader type out of range."));
}

} // namespace

std::unique_ptr<GMANLoadableShader> resolveLoadableShader(std::string const& requestName, std::string const& name,
                                                          GMANParameterList const& parameters,
                                                          TextureRegistry& textures, GMANShader::ShaderType expected) {
  const auto objectName = pluginFileName(name);
  try {
    auto resolved = std::make_unique<GMANLoadableShader>(objectName.c_str(), parameters, textures);
    if (resolved->getType() != expected) {
      auto requestedKind = requestName;
      if (!requestedKind.empty()) {
        requestedKind.front() = asciiLower(requestedKind.front());
      }
      const auto message = "Specified " + requestedKind + " shader is not " + nounPhraseFor(expected) + " shader.";
      throw(GMANError(RIE_NOSHADER, RIE_SEVERE, message.c_str()));
    }
    return resolved;
  } catch (GMANError const& loadError) {
    const auto message = requestName + " \"" + name + "\" failed to load: " + loadError.getMessage();
    auto report = GMANError(RIE_NOSHADER, RIE_ERROR, message.c_str());
    GMANHandleError(report);
    return nullptr;
  }
}

} // namespace gman
