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
extern GMAN_EXPORT const gman::Real DefaultCropWindowXMIN;
extern GMAN_EXPORT const gman::Real DefaultCropWindowXMAX;
extern GMAN_EXPORT const gman::Real DefaultCropWindowYMIN;
extern GMAN_EXPORT const gman::Real DefaultCropWindowYMAX;

extern GMAN_EXPORT const gman::Real DefaultClippingNear;
extern GMAN_EXPORT const gman::Real DefaultClippingFar;

extern GMAN_EXPORT const gman::Real DefaultFStop;

extern GMAN_EXPORT const gman::Real DefaultShutterOpen;
extern GMAN_EXPORT const gman::Real DefaultShutterClose;

/******* ******* DISPLAY OPTIONS ******* *******/
extern GMAN_EXPORT const gman::Real DefaultPixelSamplesX;
extern GMAN_EXPORT const gman::Real DefaultPixelSamplesY;

extern GMAN_EXPORT const RtFilterFunc DefaultFilterFunc;
extern GMAN_EXPORT const gman::Real DefaultFilterXWidth;
extern GMAN_EXPORT const gman::Real DefaultFilterYWidth;

extern GMAN_EXPORT const gman::Real DefaultGain;
extern GMAN_EXPORT const gman::Real DefaultGamma;

extern GMAN_EXPORT const int DefaultColorQuantizerOne;
extern GMAN_EXPORT const int DefaultColorQuantizerMin;
extern GMAN_EXPORT const int DefaultColorQuantizerMax;
extern GMAN_EXPORT const gman::Real DefaultColorQuantizerDA;

extern GMAN_EXPORT const int DefaultDepthQuantizerOne;

/******* ******* ADDITIONAL OPTIONS ******* *******/
extern GMAN_EXPORT const int DefaultColorSamples;
extern GMAN_EXPORT const gman::Real DefaultCSMatrixNRGB[9];
extern GMAN_EXPORT const gman::Real DefaultCSMatrixRGBN[9];

extern GMAN_EXPORT const gman::Real DefaultRelativeDetail;

extern GMAN_EXPORT const GMANColor DefaultBGColor;

extern GMAN_EXPORT const GMANAlpha DefaultAlpha; // opaque

extern GMAN_EXPORT const int GMANDisplayXRES;
extern GMAN_EXPORT const int GMANDisplayYRES;
extern GMAN_EXPORT const gman::Real GMANDisplayPAR;
