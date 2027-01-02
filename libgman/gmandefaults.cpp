/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 1999-2002 John Cairns <john@2ad.com>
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
#include "gmancolor.h"
#include "gmandefaults.h"
#include "gmanreal.h"
#include "ri.h"

const gman::Real kDefaultCropWindowXMin = 0.0;
const gman::Real kDefaultCropWindowXMax = 1.0;
const gman::Real kDefaultCropWindowYMin = 0.0;
const gman::Real kDefaultCropWindowYMax = 1.0;

const gman::Real kDefaultClippingNear = (gman::Real)RI_EPSILON;
const gman::Real kDefaultClippingFar = (gman::Real)RI_INFINITY;

const gman::Real kDefaultFStop = RI_INFINITY;

const gman::Real kDefaultShutterOpen = 0;
const gman::Real kDefaultShutterClose = 0;

/******* ******* DISPLAY OPTIONS ******* *******/
const gman::Real kDefaultPixelSamplesX = 2;
const gman::Real kDefaultPixelSamplesY = 2;

const RtFilterFunc kDefaultFilterFunc = RiGaussianFilter;
const gman::Real kDefaultFilterXWidth = 2;
const gman::Real kDefaultFilterYWidth = 2;

const gman::Real kDefaultGain = 1;
const gman::Real kDefaultGamma = 1;

const int kDefaultColorQuantizerOne = 255;
const int kDefaultColorQuantizerMin = 0;
const int kDefaultColorQuantizerMax = 255;
const gman::Real kDefaultColorQuantizerDA = 0.5;

const int kDefaultDepthQuantizerOne = 0;

/******* ******* ADDITIONAL OPTIONS ******* *******/
const int kDefaultColorSamples = 3;
const gman::Real kDefaultCSMatrixNRGB[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
const gman::Real kDefaultCSMatrixRGBN[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

const gman::Real kDefaultRelativeDetail = 1.0;

const GMANColor kDefaultBGColor = gman::kBlack;

const GMANAlpha kDefaultAlpha(1.0); // opaque

const int kDisplayXRes = 100;
const int kDisplayYRes = 100;
const gman::Real kDisplayPar = 1.0;
