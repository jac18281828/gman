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
 * A copy owns what it holds: a GMANBlobby or GMANSubdivisionMesh copy keeps
 * arrays of its own and outlives its source.
 */

#include <string>
#include <vector>

#include "check.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanprimitives.h"
#include "ri.h"

namespace {

class TestBlobby : public GMANBlobby {
public:
  using GMANBlobby::GMANBlobby;

  RtInt leafCount() const { return nleaf; }
  RtInt codeCount() const { return ncode; }
  RtInt floatCount() const { return nfloat; }
  RtInt stringCount() const { return nstrings; }
  std::vector<RtInt> const& codes() const { return code; }
  std::vector<RtFloat> const& floatValues() const { return floats; }
  std::vector<std::string> const& stringValues() const { return strings; }
};

class TestSubdivisionMesh : public GMANSubdivisionMesh {
public:
  using GMANSubdivisionMesh::GMANSubdivisionMesh;

  RtToken schemeName() const { return scheme; }
  RtInt faceCount() const { return nfaces; }
  RtInt tagCount() const { return ntags; }
  std::vector<RtInt> const& faceSizes() const { return nvertices; }
  std::vector<RtInt> const& faceVertices() const { return vertices; }
  std::vector<GMANSubdivisionTag> const& tagList() const { return tags; }
};

void checkBlobbyHolds(TestBlobby const& blobby, std::string const& label) {
  const std::vector<RtInt> expectedCode = {1001, 0, 1001, 1, 1002, 2, 0, 1};
  const std::vector<RtFloat> expectedFloats = {RtFloat{0.5}, RtFloat{2.5}, RtFloat{-1.25}};
  const std::vector<std::string> expectedStrings = {"first", "second"};
  check(blobby.leafCount() == 3, label + ": leaf count");
  check(blobby.codeCount() == 8, label + ": code count");
  check(blobby.codes() == expectedCode, label + ": codes");
  check(blobby.floatCount() == 3, label + ": float count");
  check(blobby.floatValues() == expectedFloats, label + ": floats");
  check(blobby.stringCount() == 2, label + ": string count");
  check(blobby.stringValues() == expectedStrings, label + ": strings");
}

void checkMeshHolds(TestSubdivisionMesh const& mesh, std::string const& label) {
  const std::vector<RtInt> expectedSizes = {4, 3};
  const std::vector<RtInt> expectedVertices = {0, 1, 2, 3, 3, 2, 4};
  check(std::string(mesh.schemeName()) == "catmull-clark", label + ": scheme");
  check(mesh.faceCount() == 2, label + ": face count");
  check(mesh.faceSizes() == expectedSizes, label + ": face sizes");
  check(mesh.faceVertices() == expectedVertices, label + ": vertices");
  check(mesh.tagCount() == 2, label + ": tag count");
  check(mesh.tagList().size() == 2, label + ": tags held");
  if (mesh.tagList().size() != 2) {
    return;
  }
  const std::vector<RtInt> expectedCreaseInts = {2};
  const std::vector<RtFloat> expectedCreaseFloats = {RtFloat{3.5}};
  const std::vector<RtFloat> expectedHoleFloats = {RtFloat{1.5}, RtFloat{2.5}};
  GMANSubdivisionTag const& crease = mesh.tagList()[0];
  GMANSubdivisionTag const& hole = mesh.tagList()[1];
  check(std::string(crease.name()) == "crease", label + ": tag 0 name");
  check(crease.intArgs() == expectedCreaseInts, label + ": tag 0 int args");
  check(crease.floatArgs() == expectedCreaseFloats, label + ": tag 0 float args");
  check(std::string(hole.name()) == "hole", label + ": tag 1 name");
  check(hole.intArgs().empty(), label + ": tag 1 int args");
  check(hole.floatArgs() == expectedHoleFloats, label + ": tag 1 float args");
}

void checkCopiedArraysAreOwned() {
  const GMANParameterList none;

  RtInt code[] = {1001, 0, 1001, 1, 1002, 2, 0, 1};
  RtFloat floatValues[] = {RtFloat{0.5}, RtFloat{2.5}, RtFloat{-1.25}};
  char first[] = "first";
  char second[] = "second";
  RtString strings[] = {first, second};
  auto blobbySource = gman::make<TestBlobby>(3, 8, code, 3, floatValues, 2, strings, none);
  auto blobbyCopy = gman::make<TestBlobby>(*blobbySource);
  check(blobbyCopy->codes().data() != blobbySource->codes().data(), "C4: a blobby copy's code array is its own");
  check(blobbyCopy->floatValues().data() != blobbySource->floatValues().data(),
        "C4: a blobby copy's float array is its own");
  check(blobbyCopy->stringValues().data() != blobbySource->stringValues().data(),
        "C4: a blobby copy's string array is its own");
  blobbySource.reset();
  checkBlobbyHolds(*blobbyCopy, "C4: a blobby copy outlives its source");

  RtInt nverts[] = {4, 3};
  RtInt verts[] = {0, 1, 2, 3, 3, 2, 4};
  RtToken tags[] = {"crease", "hole"};
  RtInt numargs[] = {1, 1, 0, 2};
  RtInt intArgs[] = {2};
  RtFloat floatArgs[] = {RtFloat{3.5}, RtFloat{1.5}, RtFloat{2.5}};
  auto meshSource =
      gman::make<TestSubdivisionMesh>("catmull-clark", 2, nverts, verts, 2, tags, numargs, intArgs, floatArgs, none);
  auto meshCopy = gman::make<TestSubdivisionMesh>(*meshSource);
  check(meshCopy->faceSizes().data() != meshSource->faceSizes().data(), "C4: a mesh copy's face-size array is its own");
  check(meshCopy->faceVertices().data() != meshSource->faceVertices().data(),
        "C4: a mesh copy's vertex array is its own");
  check(meshCopy->tagList().data() != meshSource->tagList().data(), "C4: a mesh copy's tag array is its own");
  meshSource.reset();
  checkMeshHolds(*meshCopy, "C4: a mesh copy outlives its source");
}

} // namespace

int main() {
  checkCopiedArraysAreOwned();
  return checkSummary("clone holds");
}
