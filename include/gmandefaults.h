/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 1999-2001 John Cairns <john@2ad.com>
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

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanreal.h"
#include "ri.h"

/* Some important default values */

/******* ******* CAMERA OPTIONS ******* *******/
extern GMAN_EXPORT const gman::Real kDefaultCropWindowXMin;
extern GMAN_EXPORT const gman::Real kDefaultCropWindowXMax;
extern GMAN_EXPORT const gman::Real kDefaultCropWindowYMin;
extern GMAN_EXPORT const gman::Real kDefaultCropWindowYMax;

extern GMAN_EXPORT const gman::Real kDefaultClippingNear;
extern GMAN_EXPORT const gman::Real kDefaultClippingFar;

extern GMAN_EXPORT const gman::Real kDefaultFStop;

extern GMAN_EXPORT const gman::Real kDefaultShutterOpen;
extern GMAN_EXPORT const gman::Real kDefaultShutterClose;

/******* ******* DISPLAY OPTIONS ******* *******/
extern GMAN_EXPORT const gman::Real kDefaultPixelSamplesX;
extern GMAN_EXPORT const gman::Real kDefaultPixelSamplesY;

extern GMAN_EXPORT const RtFilterFunc kDefaultFilterFunc;
extern GMAN_EXPORT const gman::Real kDefaultFilterXWidth;
extern GMAN_EXPORT const gman::Real kDefaultFilterYWidth;

extern GMAN_EXPORT const gman::Real kDefaultGain;
extern GMAN_EXPORT const gman::Real kDefaultGamma;

extern GMAN_EXPORT const int kDefaultColorQuantizerOne;
extern GMAN_EXPORT const int kDefaultColorQuantizerMin;
extern GMAN_EXPORT const int kDefaultColorQuantizerMax;
extern GMAN_EXPORT const gman::Real kDefaultColorQuantizerDA;

extern GMAN_EXPORT const int kDefaultDepthQuantizerOne;

/******* ******* ADDITIONAL OPTIONS ******* *******/
extern GMAN_EXPORT const int kDefaultColorSamples;
extern GMAN_EXPORT const gman::Real kDefaultCSMatrixNRGB[9];
extern GMAN_EXPORT const gman::Real kDefaultCSMatrixRGBN[9];

extern GMAN_EXPORT const gman::Real kDefaultRelativeDetail;

extern GMAN_EXPORT const GMANColor kDefaultBGColor;

extern GMAN_EXPORT const GMANAlpha kDefaultAlpha; // opaque

extern GMAN_EXPORT const int kDisplayXRes;
extern GMAN_EXPORT const int kDisplayYRes;
extern GMAN_EXPORT const gman::Real kDisplayPar;
