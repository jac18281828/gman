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

#include "gman/export.h"
#include "gmanattributes.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "ri.h"

/*
 * RenderMan API GMANPrimitiveFactory
 *
 */

class GMAN_EXPORT GMANPrimitiveFactory {
public:
  GMANPrimitiveFactory(); // default constructor

  virtual ~GMANPrimitiveFactory(); // default destructor

  /*
   * Renderer Specific primitives
   *
   * Each renderer provides its own primitive factory, and each
   * factory provides its own primitives.
   *
   */
  // One call per polygon request that yields a mesh: Polygon, GeneralPolygon,
  // PointsPolygons and PointsGeneralPolygons all reach this one virtual,
  // each normalised into mesh's faces and loops by the factory that built
  // it. Every index mesh holds is valid, so an implementation need not
  // guard against a null "P" or an empty face. Returns one primitive joining
  // every surviving face's geometry, or an empty owner when no face survives.
  virtual gman::Owned<GMANPrimitive> getRSPolygonMesh(GMANPolygonMesh const& mesh, GMANOptions const& opt,
                                                      GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSPatch(RtToken type, GMANParameterList pl, GMANOptions const& opt,
                                                GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSPatchMesh(RtToken type, int nu, RtToken uwrap, int nv, RtToken vwrap,
                                                    GMANParameterList pl, GMANOptions const& opt,
                                                    GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSNuPatch(int nu, int uorder, gman::Real uknot[], gman::Real umin,
                                                  gman::Real umax, int nv, int vorder, gman::Real vknot[],
                                                  gman::Real vmin, gman::Real vmax, GMANParameterList pl,
                                                  GMANOptions const& opt, GMANAttributes const& attr,
                                                  GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSSphere(gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                                 GMANParameterList pl, GMANOptions const& opt,
                                                 GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSCone(gman::Real height, gman::Real radius, gman::Real tmax,
                                               GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                               GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSCylinder(gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                                   GMANParameterList pl, GMANOptions const& opt,
                                                   GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSHyperboloid(RtPoint point1, RtPoint point2, gman::Real tmax,
                                                      GMANParameterList pl, GMANOptions const& opt,
                                                      GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSParaboloid(gman::Real rmax, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                                     GMANParameterList pl, GMANOptions const& opt,
                                                     GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSDisk(gman::Real height, gman::Real radius, gman::Real tmax,
                                               GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                               GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSTorus(gman::Real majrad, gman::Real minrad, gman::Real phimin,
                                                gman::Real phimax, gman::Real tmax, GMANParameterList pl,
                                                GMANOptions const& opt, GMANAttributes const& attr,
                                                GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSBlobby(int nleaf, int ncode, int code[], int nflt, gman::Real flt[], int nstr,
                                                 RtToken str[], GMANParameterList pl, GMANOptions const& opt,
                                                 GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSPoints(int npoints, GMANParameterList pl, GMANOptions const& opt,
                                                 GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSCurves(RtToken type, int ncurves, int nvertices[], RtToken wrap,
                                                 GMANParameterList pl, GMANOptions const& opt,
                                                 GMANAttributes const& attr, GMANTransform const& t) = 0;

  virtual gman::Owned<GMANPrimitive> getRSSubdivisionMesh(RtToken mask, int nf, int nverts[], int verts[], int ntags,
                                                          RtToken tags[], int numargs[], int intargs[],
                                                          gman::Real floatargs[], GMANParameterList pl,
                                                          GMANOptions const& opt, GMANAttributes const& attr,
                                                          GMANTransform const& t) = 0;
};
