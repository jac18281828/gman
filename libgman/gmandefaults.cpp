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

const gman::Real DefaultCropWindowXMIN = 0.0;
const gman::Real DefaultCropWindowXMAX = 1.0;
const gman::Real DefaultCropWindowYMIN = 0.0;
const gman::Real DefaultCropWindowYMAX = 1.0;

const gman::Real DefaultClippingNear = (gman::Real)RI_EPSILON;
const gman::Real DefaultClippingFar = (gman::Real)RI_INFINITY;

const gman::Real DefaultFStop = RI_INFINITY;

const gman::Real DefaultShutterOpen = 0;
const gman::Real DefaultShutterClose = 0;

/******* ******* DISPLAY OPTIONS ******* *******/
const gman::Real DefaultPixelSamplesX = 2;
const gman::Real DefaultPixelSamplesY = 2;

const RtFilterFunc DefaultFilterFunc = RiGaussianFilter;
const gman::Real DefaultFilterXWidth = 2;
const gman::Real DefaultFilterYWidth = 2;

const gman::Real DefaultGain = 1;
const gman::Real DefaultGamma = 1;

const int DefaultColorQuantizerOne = 255;
const int DefaultColorQuantizerMin = 0;
const int DefaultColorQuantizerMax = 255;
const gman::Real DefaultColorQuantizerDA = 0.5;

const int DefaultDepthQuantizerOne = 0;

/******* ******* ADDITIONAL OPTIONS ******* *******/
const int DefaultColorSamples = 3;
const gman::Real DefaultCSMatrixNRGB[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
const gman::Real DefaultCSMatrixRGBN[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

const gman::Real DefaultRelativeDetail = 1.0;

const GMANColor DefaultBGColor = gman::kBlack;

const GMANAlpha DefaultAlpha(1.0); // opaque

const int GMANDisplayXRES = 100;
const int GMANDisplayYRES = 100;
const gman::Real GMANDisplayPAR = 1.0;
