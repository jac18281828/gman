/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "gmanbbox.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanemitter.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanprogresspace.h"
#include "gmanradiositymesh.h"
#include "gmanradiositypass.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanrenderprogress.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"

namespace {

// The default element size divides the world's largest bounding-box side
// by this many divisions -- a scene-relative default, since an absolute
// size would dice a large scene up to the mesh's division cap and the
// solve's cost grows with the square of the element count. Eight gives a
// box wall about 8 x 8 elements.
constexpr std::size_t kDefaultElementDivisions = 8;

// The largest side of the box bounding every finite-bounded primitive in
// world, divided by kDefaultElementDivisions; 0 with no such primitive. The
// side only sizes a default of about eight elements, which a box one float
// step loose changes by a rounding error.
gman::Real defaultElementSize(GMANWorld const& world) {
  auto any = false;
  auto boxMin = GMANPoint();
  auto boxMax = GMANPoint();
  for (auto const& primitive : world.ofType<GMANRayPrimitive>()) {
    if (!primitive.getBBox().isBounded()) {
      continue;
    }
    const auto lo = primitive.getBBox().getMin();
    const auto hi = primitive.getBBox().getMax();
    if (!any) {
      boxMin = lo;
      boxMax = hi;
      any = true;
    } else {
      boxMin = gman::pointMin(boxMin, lo);
      boxMax = gman::pointMax(boxMax, hi);
    }
  }
  if (!any) {
    return 0;
  }
  const auto dx = boxMax.getX() - boxMin.getX();
  const auto dy = boxMax.getY() - boxMin.getY();
  const auto dz = boxMax.getZ() - boxMin.getZ();
  const auto largest = std::max({dx, dy, dz});
  return largest / (gman::Real)kDefaultElementDivisions;
}

// options' element size when set, defaultElementSize(world) otherwise --
// 0 either from an empty world or one whose every primitive has an
// infinite bbox.
gman::Real resolveElementSize(GMANWorld const& world, GMANOptions const& options) {
  const auto configured = options.getRadiosityElementSize();
  return configured > (gman::Real)0 ? configured : defaultElementSize(world);
}

// The ray along -N onto P from just off the surface on N's side.
GMANRay rayOnto(GMANPoint const& P, GMANVector const& N, gman::Real surfaceMagnitude) {
  return GMANRay(gman::offsetOrigin(P, N, N, surfaceMagnitude), -N);
}

// The SurfacePoint the ray tracer would shade where rayOnto P meets primitive, or nothing.
std::optional<gman::SurfacePoint> castOnto(GMANRayPrimitive const& primitive, GMANPoint const& P, GMANVector const& N,
                                           gman::Real surfaceMagnitude) {
  const auto ray = rayOnto(P, N, surfaceMagnitude);
  auto hit = GMANHit();
  if (!primitive.intersect(ray, hit)) {
    return std::nullopt;
  }
  return gman::hitSurfacePoint(ray, hit);
}

// The SurfacePoint of a hit at P with u = v = 0, which stands in where no cast meets primitive.
gman::SurfacePoint assumedSurfacePoint(GMANRayPrimitive const& primitive, GMANPoint const& P, GMANVector const& N,
                                       gman::Real surfaceMagnitude) {
  auto hit = GMANHit();
  hit.point = P;
  hit.normal = N;
  hit.primitive = &primitive;
  return gman::hitSurfacePoint(rayOnto(P, N, surfaceMagnitude), hit);
}

// The SurfacePoint the ray tracer would shade at the element's receiver: a cast onto
// gman::radiosityReceiver's point, then onto each of the element's form-factor samples in turn, each
// against the element's primitive alone, then an assumed one at the receiver when every cast misses.
gman::SurfacePoint elementSurfacePoint(GMANRadiosityMesh const& mesh, std::size_t element) {
  auto const& primitive = *mesh.getElementPrimitive(element);
  const auto receiver = gman::radiosityReceiver(mesh, element);
  if (const auto met = castOnto(primitive, receiver.P, receiver.N, receiver.surfaceMagnitude)) {
    return *met;
  }

  const auto area = gman::radiosityElementArea(mesh, element, GMANRadiositySolver::kDefaultSamples);
  const auto samples = gman::placeRadiositySamples(mesh, element, area, GMANRadiositySolver::kDefaultSamples);
  for (auto const& sample : samples) {
    if (const auto met = castOnto(primitive, sample.P, sample.N, receiver.surfaceMagnitude)) {
      return *met;
    }
  }
  return assumedSurfacePoint(primitive, receiver.P, receiver.N, receiver.surfaceMagnitude);
}

// The SurfacePoint at sample, on the face of a group that it lies on, assumed where the cast onto it
// misses.
gman::SurfacePoint sampleSurfacePoint(gman::RadiositySample const& sample) {
  const auto magnitude = sample.primitive->getMagnitude();
  const auto met = castOnto(*sample.primitive, sample.P, sample.N, magnitude);
  return met ? *met : assumedSurfacePoint(*sample.primitive, sample.P, sample.N, magnitude);
}

// The points that element's reflectance and transmittance are means over: a group's samples, since its
// faces differ, and elementSurfacePoint alone for any other element.
std::vector<gman::SurfacePoint> shadedPoints(GMANRadiosityMesh const& mesh, std::size_t element) {
  if (!mesh.getElement(element).grouped) {
    return {elementSurfacePoint(mesh, element)};
  }
  auto points = std::vector<gman::SurfacePoint>();
  const auto area = mesh.getElement(element).area;
  for (auto const& sample : gman::placeRadiositySamples(mesh, element, area, GMANRadiositySolver::kDefaultSamples)) {
    points.push_back(sampleSurfacePoint(sample));
  }
  return points;
}

// The mean of count values that add to sum. A float sum of count values in [0, 1] never rounds above
// count, so neither does their mean above 1.
GMANColor meanOf(GMANColor const& sum, std::size_t count) {
  const auto n = static_cast<gman::Real>(count);
  return GMANColor(sum.getRed() / n, sum.getGreen() / n, sum.getBlue() / n);
}

struct ElementCoefficients {
  std::vector<GMANColor> reflectance;
  std::vector<GMANColor> transmittance;
};

// Every element's reflectance, gman::albedo, and diffuse transmittance, gman::bsdf's tauD, each the
// mean over its shadedPoints through the element primitive's appearance, scaled by the coverage of its
// Opacity, which is what the shadow walk does not pass. Neither shader answer is clamped: one that
// breaks either bound fails GMANRadiositySolver::solve's checks rather than being silently clipped here.
ElementCoefficients elementCoefficients(GMANRadiosityMesh const& mesh, GMANMatrix4 const& cameraToWorld) {
  auto coefficients = ElementCoefficients{std::vector<GMANColor>(mesh.getElementCount()),
                                          std::vector<GMANColor>(mesh.getElementCount())};
  for (auto element = std::size_t{0}; element < mesh.getElementCount(); ++element) {
    auto const& appearance = mesh.getElementPrimitive(element)->getAppearance();
    const auto points = shadedPoints(mesh, element);
    auto albedo = GMANColor();
    auto transmitted = GMANColor();
    for (auto const& point : points) {
      albedo = albedo + gman::albedo(appearance, point, cameraToWorld);
      transmitted = transmitted + gman::bsdf(appearance, point, cameraToWorld).tauD();
    }
    const auto coverage = gman::clampCoverage(appearance.Os);
    coefficients.reflectance[element] = coverage * meanOf(albedo, points.size());
    coefficients.transmittance[element] = coverage * meanOf(transmitted, points.size());
  }
  return coefficients;
}

// The whole seconds since start, as gman::formatDuration writes them.
std::string elapsedSince(std::chrono::steady_clock::time_point start) {
  return gman::formatDuration(
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start));
}

// world's area emitters: every emitter gman::emitters lists that has a shape.
// A point, spot, distant or dome light reaches an element through its
// primitive's own lights.
std::vector<gman::Emitter> areaLamps(GMANWorld const& world) {
  auto lamps = gman::emitters(world);
  std::erase_if(lamps, [](gman::Emitter const& emitter) { return emitter.shape == nullptr; });
  return lamps;
}

// Logs the pass's setup phases when enabled: the meshing's start at LOGLVL_DEBUG, and each phase that ends, with the
// seconds it took, as gman::ProgressPace writes a closing line.
class SetupProgress {
public:
  explicit SetupProgress(bool enabled) : enabled(enabled) {}

  void meshing(gman::Real elementSize) {
    if (!enabled) {
      return;
    }
    debug("Radiosity: meshing the scene at element size {}", elementSize);
    phaseStart = std::chrono::steady_clock::now();
  }

  void meshed(std::size_t elements) {
    if (!enabled) {
      return;
    }
    gman::ProgressPace(phaseStart)
        .closingLine(std::format("Radiosity: meshed {} elements in {}", elements, elapsedSince(phaseStart)));
    phaseStart = std::chrono::steady_clock::now();
  }

  void reflected(std::size_t elements) const {
    if (enabled) {
      gman::ProgressPace(phaseStart)
          .closingLine(std::format("Radiosity: reflectance at {} elements in {}", elements, elapsedSince(phaseStart)));
    }
  }

private:
  bool enabled;
  std::chrono::steady_clock::time_point phaseStart;
};

} // namespace

void GMANRadiosityPass::prepare(GMANWorld const& world, GMANRayOccluder const& occluder, GMANOptions const& options) {
  mesh = GMANRadiosityMesh();
  solution = GMANRadiositySolution();
  ready = false;

  const auto elementSize = resolveElementSize(world, options);
  if (elementSize <= (gman::Real)0) {
    return;
  }

  const auto progress = gman::progressRequested(options);
  auto setup = SetupProgress(progress);
  try {
    setup.meshing(elementSize);
    mesh.build(world, elementSize, options.getCameraToWorld());
    setup.meshed(mesh.getElementCount());

    const auto coefficients = elementCoefficients(mesh, options.getCameraToWorld());
    setup.reflected(coefficients.reflectance.size());

    solution = GMANRadiositySolver().solve(mesh, occluder, coefficients.reflectance, coefficients.transmittance,
                                           areaLamps(world), GMANRadiositySolver::kDefaultSamples, 0, progress);
    ready = true;
  } catch (GMANError const& error) {
    warning("Radiosity: {}; this frame has no bounce light.", error.getMessage());
    return;
  }

  if (solution.getShotCount() == 0) {
    warning("Radiosity: direct light misses every diffuse surface, so this frame matches a plain ray trace.");
  }
  if (mesh.getSkippedCount() > 0) {
    warning("Radiosity: {} primitive(s) could not be diced, so their bounce light is missing.", mesh.getSkippedCount());
  }
  if (mesh.getCappedCount() > 0) {
    warning("Radiosity: Option \"radiosity\" \"float elementsize\" reached the mesh's division cap for {} "
            "primitive(s); the finest resolution available was used instead.",
            mesh.getCappedCount());
  }
  if (solution.reachedShotCap()) {
    warning("Radiosity: the solve reached its shot cap before converging; the indirect answer may be inaccurate.");
  }
}

GMANColor GMANRadiosityPass::irradiance(GMANHit const& hit, GMANVector const& I) const {
  if (!ready) {
    return gman::kBlack;
  }

  // The side is judged against the surface's normal at the hit: a diced
  // facet's chord normal can fall on the other side of I at a silhouette.
  const auto facing = hit.normal.dot(I);
  const auto side = facing <= (gman::Real)0 ? GMANRadiositySide::front : GMANRadiositySide::back;

  auto sum = GMANColor();
  auto total = gman::Real{0};
  const auto add = [&](std::size_t node, gman::Real weight) {
    sum = sum + weight * solution.getNodeIndirect(node, side);
    total += weight;
  };
  // A std::function holds this reference to add without allocating.
  mesh.visitNodes(hit, std::cref(add));
  return total > 0 ? (gman::Real{1} / total) * sum : gman::kBlack;
}
