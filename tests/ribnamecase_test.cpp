/* SPDX-License-Identifier: LGPL-2.1-or-later */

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
 * The parser matches a standard basis name and a pixel filter name without
 * regard to ASCII case: Basis, PixelFilter, MakeTexture and
 * MakeLatLongEnvironment each hand the renderer the same basis or filter
 * for "BOX" as for "box". tests/rib/namecase.rib spells every name in upper
 * or mixed case.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "gmanascii.h"
#include "gmanerror.h"
#include "gmanribparse.h"
#include "ri.h"

namespace {

constexpr auto MatrixSide = 4;

std::vector<RtFloat> rowMajor(RtMatrix matrix) {
  auto values = std::vector<RtFloat>();
  for (auto row = 0; row < MatrixSide; ++row) {
    for (auto column = 0; column < MatrixSide; ++column) {
      values.push_back(matrix[row][column]);
    }
  }
  return values;
}

struct BasisCall {
  std::vector<RtFloat> u;
  std::vector<RtFloat> v;
};

class NameRecordingRenderMan : public GMANASCII {
public:
  std::vector<BasisCall> bases;
  std::vector<RtFilterFunc> pixelFilters;
  std::vector<RtFilterFunc> textureFilters;
  std::vector<RtFilterFunc> environmentFilters;
  int spheres = 0;

  RtVoid RiBegin(RtToken) override {}
  RtVoid RiEnd() override {}
  RtVoid RiBasis(RtBasis ubasis, RtInt, RtBasis vbasis, RtInt) override {
    bases.push_back({rowMajor(ubasis), rowMajor(vbasis)});
  }
  RtVoid RiPixelFilter(RtFilterFunc filterfunc, RtFloat, RtFloat) override { pixelFilters.push_back(filterfunc); }
  RtVoid RiMakeTextureV(char*, char*, RtToken, RtToken, RtFilterFunc filterfunc, RtFloat, RtFloat, RtInt, RtToken[],
                        RtPointer[]) override {
    textureFilters.push_back(filterfunc);
  }
  RtVoid RiMakeLatLongEnvironmentV(char*, char*, RtFilterFunc filterfunc, RtFloat, RtFloat, RtInt, RtToken[],
                                   RtPointer[]) override {
    environmentFilters.push_back(filterfunc);
  }
  RtVoid RiSphereV(RtFloat, RtFloat, RtFloat, RtFloat, RtInt, RtToken[], RtPointer[]) override { ++spheres; }
};

bool parses(NameRecordingRenderMan& renderMan, std::string const& rib) {
  try {
    auto parser = GMANRIBParse(renderMan, rib.c_str());
    parser.parse();
  } catch (GMANError const&) {
    return false;
  }
  return true;
}

void checkBases(NameRecordingRenderMan const& renderMan) {
  const auto bezier = rowMajor(RiBezierBasis);
  const auto bspline = rowMajor(RiBSplineBasis);
  const auto catmullRom = rowMajor(RiCatmullRomBasis);
  const auto hermite = rowMajor(RiHermiteBasis);
  const auto power = rowMajor(RiPowerBasis);
  check(renderMan.bases.size() == 4, "four Basis requests arrive");
  if (renderMan.bases.size() != 4) {
    return;
  }
  check(renderMan.bases[0].u == bezier, "\"BEZIER\" is the Bezier basis");
  check(renderMan.bases[0].v == hermite, "\"Hermite\" is the Hermite basis");
  check(renderMan.bases[1].u == bspline, "\"B-Spline\" is the B-spline basis");
  check(renderMan.bases[1].v == bspline, "\"BSPLINE\" is the B-spline basis");
  check(renderMan.bases[2].u == catmullRom, "\"Catmull-Rom\" is the Catmull-Rom basis");
  check(renderMan.bases[2].v == catmullRom, "\"CATMULLROM\" is the Catmull-Rom basis");
  check(renderMan.bases[3].u == power, "\"POWER\" is the power basis");
  check(renderMan.bases[3].v == bezier, "\"Bezier\" is the Bezier basis");
}

void checkFilters(NameRecordingRenderMan const& renderMan) {
  const auto standard =
      std::vector<RtFilterFunc>{RiBoxFilter, RiTriangleFilter, RiCatmullRomFilter, RiSincFilter, RiGaussianFilter};
  check(renderMan.pixelFilters == standard, "PixelFilter \"BOX\", \"Triangle\", \"CATMULL-ROM\", \"Sinc\" and "
                                            "\"GAUSSIAN\" name the five standard filters");
  check(renderMan.textureFilters == std::vector<RtFilterFunc>{RiSincFilter}, "MakeTexture \"SINC\" is the sinc filter");
  check(renderMan.environmentFilters == std::vector<RtFilterFunc>{RiGaussianFilter},
        "MakeLatLongEnvironment \"Gaussian\" is the Gaussian filter");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto rib = std::string(argv[1]) + "/namecase.rib";

  auto renderMan = NameRecordingRenderMan();
  check(parses(renderMan, rib), "namecase.rib parses to its end");
  check(renderMan.spheres == 11, "each request is followed by its Sphere");
  checkBases(renderMan);
  checkFilters(renderMan);

  return checkSummary("a basis name and a filter name match without regard to ASCII case");
}
