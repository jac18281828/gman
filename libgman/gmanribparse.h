/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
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

#include <istream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "gman/export.h"
#include "gmanrenderman.h"
#include "gmanribtokenize.h"
#include "ri.h"

/*
 * RenderMan API gmanribparse
 *
 */

class GMAN_EXPORT GMANRIBParse {
public: // types
  typedef RtBoolean (GMANRIBParse::*RIBHandler)(RtToken keyword, GMANRIBTokenize& tokenizer);

  typedef std::map<RtToken, RIBHandler> TokenHandlerMap;
  typedef std::map<RtInt, RtLightHandle> LightHandleMap;
  typedef std::map<RtInt, RtObjectHandle> ObjectHandleMap;

  class TokenVector : public std::vector<GMANToken> {
  public:
    std::vector<std::string> toStringVector();
    std::vector<RtInt> toRtIntVector();
    std::vector<RtFloat> toRtFloatVector();
  };

  /*
   * Global static data
   */

  /* The number of RIB keywords in KeywordTable */
  static const int nKeywords;

  /* A table of all RIB keywords/commands */
  static RtToken* KeywordTable;

  /* A RIB that includes itself, directly or through a chain of archives,
   * is a hang rather than a parse error without a depth cap. */
  static const int maxArchiveDepth;

private:
  bool handlersRegistered;

  GMANRenderMan& renderMan;

  // the token stream currently being read -- the top-level RIB file or,
  // while inside ReadArchive, the archive. Gzip'd sources are transparently
  // decompressed into an in-memory stream by openRibStream, so this is an
  // istream rather than an ifstream.
  std::unique_ptr<std::istream> ribStream;

  // the directory each currently-open file (or archive) resolves its own
  // relative ReadArchive paths against, innermost last
  std::vector<std::string> includeDirs;

  // absolute, resolved paths of every file currently open, for cycle
  // detection: a RIB that reads itself, directly or through a chain of
  // archives, errors cleanly instead of hanging
  std::vector<std::string> openArchives;

  // request names skipped by skipUnknownRequest, reported once at end of
  // parse rather than once per occurrence
  std::set<std::string> skippedRequests;

  // parseParameterList's own buffers (the flattened tokens/parms arrays,
  // each key, each value) outlive the parseXxx call that built them -- the
  // RiXxxV they are handed to either copies them into a GMANParameterList
  // immediately or ignores them (most Ri*V bodies are still stubs) -- but
  // nothing downstream takes ownership. freePendingParams releases them
  // once per dispatched request; not releasing them at all is what
  // LeakSanitizer catches on the very first RIB with real parameters.
  struct PendingParamValue {
    RtPointer value;
    unsigned int count; // element count; parseArray populates it via
                        // tokenVector.size() for float arrays too, not only
                        // string arrays
    // Owns value's buffer through whichever of floatStorage, intStorage or
    // tokenStorage holds it: moving a vector preserves its buffer, so value
    // keeps pointing at that data once this struct is in pendingParamValues.
    // stringStorage owns the characters tokenStorage's pointers read. The
    // storage value does not name stays empty.
    std::vector<RtFloat> floatStorage;
    std::vector<RtInt> intStorage;
    std::vector<std::string> stringStorage;
    std::vector<RtToken> tokenStorage;
  };
  std::vector<std::unique_ptr<char[]>> pendingParamKeys;
  std::vector<PendingParamValue> pendingParamValues;
  std::vector<std::vector<RtToken>> pendingTokenArrays;
  std::vector<std::vector<RtPointer>> pendingParmArrays;
  std::vector<std::vector<RtInt>> pendingCountArrays;

  GMANRIBTokenize tokenizer;

  GMANToken currentToken;
  GMANToken lookAheadToken;

  TokenHandlerMap tokenHandlerMap;

  LightHandleMap lightHandleMap;
  ObjectHandleMap objectHandleMap;

public:
  /**
   * open the file rib, where name is the parameter to RiBegin
   */
  GMANRIBParse(GMANRenderMan& renderman, char const* rib,
               RtToken name = "gmanzbuffer"); // default constructor

  virtual ~GMANRIBParse(); // default destructor

  /*
   * This method registers the indicated rib keyword token
   * with the specified handler method, if it is not currently
   * registered, and returns false if the keyword has been
   * registered in another context.
   */
  virtual RtBoolean addHandler(RtToken keyword, RIBHandler handler);

  /*
   * the descendant parser may provide the 'addHandlers' method
   * this method registers all handlers provided by the parser
   * that have not already been registered
   */

  virtual RtVoid addHandlers(RtVoid) {}

  /*
   * parse the rib file and take any specified action based on the rib stream.
   *
   * parse searches the rib input stream for rib keyword tokens and then
   * searches for a registered rib token handler
   */
  RtVoid parse(RtVoid);

private:
  RtVoid addDefaultHandlers(RtVoid);

  const GMANToken& peekToken();
  const GMANToken& nextToken();

  // Utility functions
  RtFloat nextFloat();
  RtInt nextInt();

  // Reads the next STRING token and hands back an owning copy. A
  // std::string's destructor runs on every unwind path -- including a
  // parameter list, or a sibling copyStringToken() call, throwing before
  // the caller reaches its own cleanup -- so nothing downstream of this
  // call can leak the token by forgetting to release it.
  std::string copyStringToken();

  TokenVector parseArray(RtVoid);

  // counts[i] is the element count actually supplied for parms[i], the
  // same index space as tokens/parms -- index-aligned by construction
  // inside parseParameterList itself, since paramMap's own order is by
  // key, not push order. This struct is non-owning: the pending* members
  // own every array, valid until freePendingParams releases them.
  struct ParsedParameterList {
    RtInt n;
    RtToken* tokens;
    RtPointer* parms;
    RtInt* counts;
  };

  // Reads a request's parameter list and returns it. Throws GMANError
  // RIE_CONSISTENCY at RIE_ERROR, naming the request and the token, at the
  // first parameter that contradicts its declaration: a string literal for a
  // numeric type or a number for a string, or fewer values than one element
  // of the type. The storage already read is released with the request's.
  ParsedParameterList parseParameterList(std::string const& request);

  // the token-dispatch loop, run once for the top-level file and once more,
  // re-entrantly, for each nested ReadArchive
  RtVoid parseStream(RtVoid);

  // opens path, transparently decompressing it first if it is gzip'd
  // (detected by magic bytes, not by extension)
  static std::unique_ptr<std::istream> openRibStream(const std::string& path);

  // an unrecognized keyword: warn once per name, then consume its arguments
  // by balancing brackets so the token stream stays in sync, without
  // knowing the request's grammar
  RtVoid skipUnknownRequest(const std::string& name);

  // releases every buffer parseParameterList allocated for the request just
  // dispatched
  RtVoid freePendingParams(RtVoid);

  RtVoid parseOption(RtVoid);
  RtVoid parseDisplay(RtVoid);
  RtVoid parseFormat(RtVoid);
  RtVoid parseProjection(RtVoid);
  RtVoid parseGeometricApproximation(RtVoid);
  RtVoid parseShadingInterpolation(RtVoid);
  RtVoid parseShadingRate(RtVoid);
  RtVoid parseOrientation(RtVoid);
  RtVoid parseReverseOrientation(RtVoid);
  RtVoid parsePixelSamples(RtVoid);
  RtVoid parsePixelVariance(RtVoid);
  RtVoid parseExposure(RtVoid);
  RtVoid parseQuantize(RtVoid);
  RtVoid parseDepthOfField(RtVoid);
  RtVoid parseShutter(RtVoid);
  RtVoid parseHider(RtVoid);
  RtVoid parseColorSamples(RtVoid);
  RtVoid parseCropWindow(RtVoid);
  RtVoid parseScreenWindow(RtVoid);
  RtVoid parseClipping(RtVoid);
  RtVoid parseDeclare(RtVoid);
  RtVoid parseAttribute(RtVoid);
  RtVoid parseColor(RtVoid);
  RtVoid parseOpacity(RtVoid);
  // shader name, then a sequence int, then a parameter list -- the shape
  // parseLightSource and parseAreaLightSource both parse, differing only
  // in which RenderMan call the parsed shader name and parameter list
  // reach.
  RtVoid parseLightRequest(std::string const& request,
                           RtLightHandle (GMANRenderMan::*call)(RtToken, RtInt, RtToken*, RtPointer*));
  RtVoid parseLightSource(RtVoid);
  RtVoid parseAreaLightSource(RtVoid);
  RtVoid parseSurface(RtVoid);
  RtVoid parseCoordinateSystem(RtVoid);
  RtVoid parseIdentity(RtVoid);
  RtVoid parseTransform(RtVoid);
  RtVoid parseConcatTransform(RtVoid);
  RtVoid parseTranslate(RtVoid);
  RtVoid parseRotate(RtVoid);
  RtVoid parseScale(RtVoid);
  RtVoid parseSphere(RtVoid);
  RtVoid parseCone(RtVoid);
  RtVoid parseCylinder(RtVoid);
  RtVoid parseSides(RtVoid);
  RtVoid parseHyperboloid(RtVoid);
  RtVoid parseParaboloid(RtVoid);
  RtVoid parseTorus(RtVoid);
  RtVoid parseDisk(RtVoid);
  RtVoid parsePolygon(RtVoid);
  RtVoid parseGeneralPolygon(RtVoid);
  RtVoid parsePoints(RtVoid);
  RtVoid parsePointsPolygons(RtVoid);
  RtVoid parsePointsGeneralPolygons(RtVoid);
  RtVoid parsePatch(RtVoid);
  RtVoid parseNuPatch(RtVoid);
  RtVoid parsePatchMesh(RtVoid);
  RtVoid parseTextureCoordinates(RtVoid);
  RtVoid parseMotionBegin(RtVoid);
  RtVoid parseMotionEnd(RtVoid);
  RtVoid parseObjectBegin(RtVoid);
  RtVoid parseObjectEnd(RtVoid);
  RtVoid parseReadArchive(RtVoid);
  RtVoid parseObjectInstance(RtVoid);
  RtVoid parseBasis(RtVoid);
  RtVoid parseAtmosphere(RtVoid);
  RtVoid parseDisplacement(RtVoid);
  RtVoid parseImager(RtVoid);
  RtVoid parseIlluminate(RtVoid);

  // RISpec 3.2 requests parsed and ignored. None of these renders; each
  // still has to consume its own arguments correctly, or every request
  // after it desyncs.
  RtVoid parseCurves(RtVoid);
  RtVoid parseBlobby(RtVoid);
  RtVoid parseSubdivisionMesh(RtVoid);
  RtVoid parseProcedural(RtVoid);
  RtVoid parseSolidBegin(RtVoid);
  RtVoid parseSolidEnd(RtVoid);
  RtVoid parseDetail(RtVoid);
  RtVoid parseDetailRange(RtVoid);
  RtVoid parseRelativeDetail(RtVoid);
  RtVoid parseSkew(RtVoid);
  RtVoid parseMatte(RtVoid);
  RtVoid parseTrimCurve(RtVoid);
  RtVoid parseErrorHandler(RtVoid);
  RtVoid parseArchiveRecord(RtVoid);
  RtVoid parseMakeTexture(RtVoid);
  RtVoid parseMakeBump(RtVoid);
  RtVoid parseMakeLatLongEnvironment(RtVoid);
  RtVoid parseMakeCubeFaceEnvironment(RtVoid);
  RtVoid parseMakeShadow(RtVoid);
  RtVoid parseIfBegin(RtVoid);
  RtVoid parseElseIf(RtVoid);
  RtVoid parseElse(RtVoid);
  RtVoid parseIfEnd(RtVoid);
  RtVoid parsePixelFilter(RtVoid);

protected:
  RIBHandler defaultHandler;
};
