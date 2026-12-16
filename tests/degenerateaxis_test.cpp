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
 * RiRotate, RiSkew and GMANRotate with an axis that has no direction. RiRotate
 * and RiSkew normalize their axes once: a zero or non-finite axis, or Skew axes
 * that are parallel, reach the error handler once as RIE_MATH at RIE_ERROR and
 * the current transformation stays as it was, while an axis of any length or
 * scale gives the transformation of its unit axis. A valid Skew at too large an
 * angle throws RIE_CONSISTENCY. GMANRotate has no error channel and returns its
 * point unchanged for an axis with no direction. RiTransformPoints is a stub
 * that returns null, so the current transformation is read through
 * getTransform.
 */

#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanerror.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanrendermanimpl.h"
#include "gmanvector.h"
#include "ri.h"

GMANPoint GMANRotate(const GMANPoint& q, RtFloat angle, const GMANPoint& p1, const GMANPoint& p2);

namespace {

using namespace geometrycheck;

struct RecordedError {
  RtInt code;
  RtInt severity;
  std::string message;
};

std::vector<RecordedError> recorded;

RtVoid recordingErrorHandler(RtInt code, RtInt severity, char const* message) {
  recorded.push_back({code, severity, message});
}

class TransformReadingRenderMan : public GMANRenderManImpl {
public:
  GMANMatrix4 current() { return getTransform().interpolate(0.0); }
};

class RecordingHandler {
public:
  explicit RecordingHandler(TransformReadingRenderMan& renderMan) : renderMan(renderMan) {
    recorded.clear();
    renderMan.RiErrorHandler(recordingErrorHandler);
  }
  ~RecordingHandler() { renderMan.RiErrorHandler(RiErrorPrint); }

private:
  TransformReadingRenderMan& renderMan;
};

struct Observation {
  std::vector<RecordedError> reports;
  bool threw = false;
  RtInt thrownCode = 0;
};

template <typename Request> Observation observe(TransformReadingRenderMan& renderMan, Request&& request) {
  const auto handler = RecordingHandler(renderMan);
  auto observation = Observation();
  try {
    request(renderMan);
  } catch (GMANError const& error) {
    observation.threw = true;
    observation.thrownCode = error.getCode();
  } catch (...) {
    observation.threw = true;
  }
  observation.reports = recorded;
  return observation;
}

bool contains(std::string const& text, std::string const& part) { return text.find(part) != std::string::npos; }

template <typename Request>
void checkIgnoredWithReport(std::string const& what, std::string const& requestName, Request&& request) {
  auto renderMan = TransformReadingRenderMan();
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
  const auto before = renderMan.current();
  const auto observation = observe(renderMan, request);

  check(!observation.threw, what + ": throws nothing");
  check(observation.reports.size() == 1, what + ": one report reaches the handler");
  if (observation.reports.size() == 1) {
    const auto& report = observation.reports.front();
    check(report.code == RIE_MATH && report.severity == RIE_ERROR, what + ": the report is RIE_MATH at RIE_ERROR");
    check(contains(report.message, requestName), what + ": the message names " + requestName);
    check(contains(report.message, "the request is ignored"), what + ": the message says the request is ignored");
  }
  expectExact(what + ": the transformation is as it was", renderMan.current(), partsOf(before));
}

template <typename Request> GMANMatrix4 transformAfter(Request&& request) {
  auto renderMan = TransformReadingRenderMan();
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
  request(renderMan);
  return renderMan.current();
}

void checkRotateControl() {
  auto renderMan = TransformReadingRenderMan();
  const auto before = renderMan.current();
  const auto observation = observe(renderMan, [](auto& impl) { impl.RiRotate(90.0f, 0.0f, 0.0f, 1.0f); });

  check(!observation.threw && observation.reports.empty(), "Rotate about (0, 0, 1): no report");
  check(std::fabs(renderMan.current()[0][1]) > 0.5f, "Rotate about (0, 0, 1): the transformation changes");
  check(std::fabs(before[0][1]) < 0.5f, "Rotate about (0, 0, 1): the transformation starts as the identity");
}

void checkRotateRefusesAnAxisWithNoDirection() {
  constexpr auto nan = std::numeric_limits<RtFloat>::quiet_NaN();
  constexpr auto infinity = std::numeric_limits<RtFloat>::infinity();
  checkIgnoredWithReport("Rotate about the zero axis", "Rotate",
                         [](auto& impl) { impl.RiRotate(30.0f, 0.0f, 0.0f, 0.0f); });
  checkIgnoredWithReport("Rotate about an axis with a NaN component", "Rotate",
                         [](auto& impl) { impl.RiRotate(30.0f, 0.0f, nan, 1.0f); });
  checkIgnoredWithReport("Rotate about an axis with an infinite component", "Rotate",
                         [](auto& impl) { impl.RiRotate(30.0f, infinity, 0.0f, 1.0f); });
}

void checkRotateNormalizesItsAxis() {
  const auto unit = transformAfter([](auto& impl) { impl.RiRotate(40.0f, 0.0f, 0.0f, 1.0f); });
  const auto doubled = transformAfter([](auto& impl) { impl.RiRotate(40.0f, 0.0f, 0.0f, 2.0f); });
  expectExact("Rotate about (0, 0, 2) matches (0, 0, 1)", doubled, partsOf(unit));
}

void checkRotateIsScaleSafe() {
  constexpr auto underflowing = std::numeric_limits<RtFloat>::min();
  const auto overflowing = std::sqrt(std::numeric_limits<RtFloat>::max());
  const auto reference = transformAfter([](auto& impl) { impl.RiRotate(40.0f, 1.0f, 2.0f, 2.0f); });

  for (const auto scale : {underflowing, overflowing}) {
    auto renderMan = TransformReadingRenderMan();
    renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
    const auto observation =
        observe(renderMan, [scale](auto& impl) { impl.RiRotate(40.0f, scale * 1.0f, scale * 2.0f, scale * 2.0f); });
    const auto what = std::format("Rotate about (1, 2, 2) scaled by {}", scale);
    check(!observation.threw && observation.reports.empty(), what + ": no report");
    expectClose(what + ": the transformation of the unit axis", renderMan.current(), partsOf(reference), 8);
  }
}

void checkGMANRotate() {
  const auto q = GMANPoint(1.0f, 0.0f, 0.0f);
  const auto origin = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto quarterTurn = std::numbers::pi_v<RtFloat> / 2;
  const auto turned = GMANRotate(q, quarterTurn, origin, GMANPoint(0.0f, 0.0f, 1.0f));
  const auto turnedAboutALongerAxis = GMANRotate(q, quarterTurn, origin, GMANPoint(0.0f, 0.0f, 2.0f));
  const auto matrix = gman::rot<RtFloat>(quarterTurn, 0.0f, 0.0f, 1.0f);

  expectClose("GMANRotate a quarter turn about z", turned, partsOf(gman::transformPoint(matrix, q)), 4);
  expectExact("GMANRotate about an axis of length 2 matches length 1", turnedAboutALongerAxis, partsOf(turned));

  const auto point = GMANPoint(4.0f, 5.0f, 6.0f);
  const auto axisPoint = GMANPoint(1.0f, 2.0f, 3.0f);
  expectExact("GMANRotate about equal points returns its point", GMANRotate(point, quarterTurn, axisPoint, axisPoint),
              partsOf(point));
}

void checkSkewControl() {
  auto renderMan = TransformReadingRenderMan();
  const auto observation =
      observe(renderMan, [](auto& impl) { impl.RiSkew(30.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f); });

  check(!observation.threw && observation.reports.empty(), "Skew of (1, 0, 0) toward (0, 1, 0): no report");
  check(std::fabs(renderMan.current()[0][1]) > 0.5f, "Skew of (1, 0, 0) toward (0, 1, 0): the transformation changes");
}

void checkSkewRefusesAxesWithNoDirection() {
  constexpr auto nan = std::numeric_limits<RtFloat>::quiet_NaN();
  constexpr auto infinity = std::numeric_limits<RtFloat>::infinity();
  for (const auto angle : {30.0f, -30.0f}) {
    const auto suffix = std::format(" at {} degrees", angle);
    checkIgnoredWithReport("Skew with a zero b" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); });
    checkIgnoredWithReport("Skew with a zero a" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f); });
    checkIgnoredWithReport("Skew with a NaN component" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 1.0f, nan, 0.0f, 0.0f, 1.0f, 0.0f); });
    checkIgnoredWithReport("Skew with an infinite component" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 1.0f, 0.0f, 0.0f, 0.0f, infinity, 0.0f); });
    checkIgnoredWithReport("Skew with a parallel pair" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 1.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f); });
    checkIgnoredWithReport("Skew with an antiparallel pair" + suffix, "Skew",
                           [angle](auto& impl) { impl.RiSkew(angle, 1.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f); });
  }
}

void checkSkewAtATooLargeAngle() {
  auto renderMan = TransformReadingRenderMan();
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
  const auto before = renderMan.current();
  const auto observation =
      observe(renderMan, [](auto& impl) { impl.RiSkew(135.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f); });

  check(observation.threw && observation.thrownCode == RIE_CONSISTENCY, "Skew of 135 degrees: throws RIE_CONSISTENCY");
  check(observation.reports.empty(), "Skew of 135 degrees: no report reaches the handler");
  expectExact("Skew of 135 degrees: the transformation is as it was", renderMan.current(), partsOf(before));
}

void checkSkewNormalizesItsAxes() {
  const auto unit = transformAfter([](auto& impl) { impl.RiSkew(30.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f); });
  const auto scaled = transformAfter([](auto& impl) { impl.RiSkew(30.0f, 5.0f, 0.0f, 0.0f, 0.0f, 0.25f, 0.0f); });
  expectExact("Skew of axes (5, 0, 0) and (0, 0.25, 0) matches the unit axes", scaled, partsOf(unit));
}

} // namespace

int main() {
  checkRotateControl();
  checkRotateRefusesAnAxisWithNoDirection();
  checkRotateNormalizesItsAxis();
  checkRotateIsScaleSafe();
  checkGMANRotate();
  checkSkewControl();
  checkSkewRefusesAxesWithNoDirection();
  checkSkewAtATooLargeAngle();
  checkSkewNormalizesItsAxes();
  return checkSummary("degenerateaxis: all checks passed");
}
