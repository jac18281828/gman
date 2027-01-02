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

#pragma once

#include <type_traits>

#include "gmantypes.h"

/// A colour of three samples, immutable once built: the world frozen at RiWorldEnd is shared across threads, so a
/// colour is replaced whole and every operation on it returns a new value. GMANColor and GMANAlpha name its two
/// uses.
template <class SampleType> class GMANColorBase {
public:
  typedef SampleType ColorSampleType;

  // A transfer curve -- gamma, and the clamping the drivers narrow through --
  // is defined over normalized floating-point samples. A byte instantiation
  // answers false, and the code that needs the guarantee asserts on this.
  static constexpr bool kHasFloatingPointSamples = std::is_floating_point_v<SampleType>;

protected:
  /* Value-initialized: the default constructor below left these indeterminate,
   * so a default-constructed colour carried garbage and gcc flagged every use
   * of one under -Werror=maybe-uninitialized. Black is the sane default. */
  SampleType r{}; // red
  SampleType g{}; // green
  SampleType b{}; // blue

public:
  GMANColorBase() = default; // default constructor

  // set each of the color values on construction
  constexpr GMANColorBase(SampleType rval, SampleType gval, SampleType bval) {

    r = rval;
    g = gval;
    b = bval;
  };

  constexpr GMANColorBase(SampleType sval) { r = g = b = sval; };

  // Copy, move and destruction are the implicit ones. Spelling them out cost
  // the class its triviality, and a class non-trivial for the purposes of
  // calls returns through a hidden pointer instead of in registers.

  // less comparison for use by MSVC templates
  bool operator<(const GMANColorBase& c) const { return ((r < c.r) && (g < c.g) && (b < c.b)); }

  constexpr SampleType getRed() const { return r; };
  constexpr SampleType getGreen() const { return g; };
  constexpr SampleType getBlue() const { return b; };

  void setRed(SampleType) = delete;
  void setGreen(SampleType) = delete;
  void setBlue(SampleType) = delete;
  void scale(SampleType) = delete;
  GMANColorBase& operator+=(const GMANColorBase&) = delete;
  GMANColorBase& operator-=(const GMANColorBase&) = delete;
  GMANColorBase& operator/=(SampleType) = delete;
};

// combine two colors
template <class ColorObj, class AlphaObj> struct GMANCombineBase {
  ColorObj operator()(const ColorObj& c1, const ColorObj& c2, const AlphaObj& a) {
    const auto res = ColorObj(c1.getRed() + (c2.getRed() - c1.getRed()) * a.getRed(),
                              c1.getGreen() + (c2.getGreen() - c1.getGreen()) * a.getGreen(),
                              c1.getBlue() + (c2.getBlue() - c1.getBlue()) * a.getBlue());

    return res;
  };
};

/// True when any of the three types is unsigned char.
template <class R, class G, class B>
concept GMANAnyUnsignedChar =
    std::is_same_v<R, unsigned char> || std::is_same_v<G, unsigned char> || std::is_same_v<B, unsigned char>;

// default color type
class GMANColor : public GMANColorBase<GMANColorSample> {
public:
  constexpr GMANColor() : GMANColorBase<GMANColorSample>() {}; // default constructor

  // set each of the color values on construction
  constexpr GMANColor(GMANColorSample rval, GMANColorSample gval, GMANColorSample bval)
      : GMANColorBase<GMANColorSample>(rval, gval, bval) {

        };

  // set each color value with one value
  constexpr GMANColor(GMANColorSample sval) : GMANColorBase<GMANColorSample>(sval) {};

  /// An unsigned char is not a sample: a caller holding bytes divides each by 255.
  template <class R, class G, class B>
    requires GMANAnyUnsignedChar<R, G, B>
  GMANColor(R, G, B) = delete;
};

// default alpha type
class GMANAlpha : public GMANColorBase<GMANColorSample> {
public:
  GMANAlpha() : GMANColorBase<GMANColorSample>() {}; // default constructor

  // set each of the color values on construction
  GMANAlpha(GMANColorSample rval, GMANColorSample gval, GMANColorSample bval)
      : GMANColorBase<GMANColorSample>(rval, gval, bval) {

        };

  // set each color value with one value
  GMANAlpha(GMANColorSample sval) : GMANColorBase<GMANColorSample>(sval) {};

  /// An unsigned char is not a sample: a caller holding bytes divides each by 255.
  template <class R, class G, class B>
    requires GMANAnyUnsignedChar<R, G, B>
  GMANAlpha(R, G, B) = delete;
};

namespace gman {

/// Every channel 0.
constexpr GMANColor kBlack(GMANColorSample{0});

/// Every channel 1.
constexpr GMANColor kWhite(GMANColorSample{1});

/// True when every channel is exactly 0.
constexpr bool isBlack(GMANColor const& color) {
  return color.getRed() == GMANColorSample{0} && color.getGreen() == GMANColorSample{0} &&
         color.getBlue() == GMANColorSample{0};
}

} // namespace gman

template <class T>
concept GMANColorValue = std::is_same_v<T, GMANColor> || std::is_same_v<T, GMANAlpha>;

/// Channel-wise sum.
template <GMANColorValue T> T operator+(T const& a, T const& b) {
  return T(a.getRed() + b.getRed(), a.getGreen() + b.getGreen(), a.getBlue() + b.getBlue());
}

/// Channel-wise difference. gman::kWhite - c is the transmittance of a surface of opacity c.
template <GMANColorValue T> T operator-(T const& a, T const& b) {
  return T(a.getRed() - b.getRed(), a.getGreen() - b.getGreen(), a.getBlue() - b.getBlue());
}

/// Channel-wise product: how an attenuation composes with a colour or with another attenuation.
template <GMANColorValue T> T operator*(T const& a, T const& b) {
  return T(a.getRed() * b.getRed(), a.getGreen() * b.getGreen(), a.getBlue() * b.getBlue());
}

/// Every channel times the scalar.
template <GMANColorValue T> T operator*(T const& a, typename T::ColorSampleType s) {
  return T(a.getRed() * s, a.getGreen() * s, a.getBlue() * s);
}

/// Every channel times the scalar.
template <GMANColorValue T> T operator*(typename T::ColorSampleType s, T const& a) {
  return T(a.getRed() * s, a.getGreen() * s, a.getBlue() * s);
}

/// Every channel divided by the scalar.
template <GMANColorValue T> T operator/(T const& a, typename T::ColorSampleType s) {
  return T(a.getRed() / s, a.getGreen() / s, a.getBlue() / s);
}

typedef GMANCombineBase<GMANColor, GMANAlpha> GMANCombine;
typedef GMANCombineBase<GMANAlpha, GMANAlpha> GMANAlphaCombine;
