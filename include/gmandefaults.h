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
#include "ri.h"

/* Some important default values */

/******* ******* CAMERA OPTIONS ******* *******/
extern GMAN_EXPORT const RtFloat DefaultCropWindowXMIN;
extern GMAN_EXPORT const RtFloat DefaultCropWindowXMAX;
extern GMAN_EXPORT const RtFloat DefaultCropWindowYMIN;
extern GMAN_EXPORT const RtFloat DefaultCropWindowYMAX;

extern GMAN_EXPORT const RtFloat DefaultClippingNear;
extern GMAN_EXPORT const RtFloat DefaultClippingFar;

extern GMAN_EXPORT const RtFloat DefaultFStop;

extern GMAN_EXPORT const RtFloat DefaultShutterOpen;
extern GMAN_EXPORT const RtFloat DefaultShutterClose;

/******* ******* DISPLAY OPTIONS ******* *******/
extern GMAN_EXPORT const RtFloat DefaultPixelSamplesX;
extern GMAN_EXPORT const RtFloat DefaultPixelSamplesY;

extern GMAN_EXPORT const RtFilterFunc DefaultFilterFunc;
extern GMAN_EXPORT const RtFloat DefaultFilterXWidth;
extern GMAN_EXPORT const RtFloat DefaultFilterYWidth;

extern GMAN_EXPORT const RtFloat DefaultGain;
extern GMAN_EXPORT const RtFloat DefaultGamma;

extern GMAN_EXPORT const RtInt DefaultColorQuantizerOne;
extern GMAN_EXPORT const RtInt DefaultColorQuantizerMin;
extern GMAN_EXPORT const RtInt DefaultColorQuantizerMax;
extern GMAN_EXPORT const RtFloat DefaultColorQuantizerDA;

extern GMAN_EXPORT const RtInt DefaultDepthQuantizerOne;

/******* ******* ADDITIONAL OPTIONS ******* *******/
extern GMAN_EXPORT const RtInt DefaultColorSamples;
extern GMAN_EXPORT const RtFloat DefaultCSMatrixNRGB[9];
extern GMAN_EXPORT const RtFloat DefaultCSMatrixRGBN[9];

extern GMAN_EXPORT const RtFloat DefaultRelativeDetail;

extern GMAN_EXPORT const GMANColor DefaultBGColor;

extern GMAN_EXPORT const GMANAlpha DefaultAlpha; // opaque

extern GMAN_EXPORT const RtInt GMANDisplayXRES;
extern GMAN_EXPORT const RtInt GMANDisplayYRES;
extern GMAN_EXPORT const RtFloat GMANDisplayPAR;
