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
 * Where gman reads a scene from: a plain or gzip'd file, a named pipe and
 * /dev/stdin, each opened once and read as a stream. A source that draws exits
 * 0, prints nothing and writes the pictures the short scene writes from a plain
 * file. A damaged gzip, read by gman or by ReadArchive, stops at the read error
 * after the requests before the damage have run. A directory, named on the command line or to ReadArchive,
 * stops at an error rather than reading as an empty scene. A scene that a 64 KB
 * block ends inside a token of draws as it does uncut.
 */

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include <zlib.h>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "check.h"
#include "rungman.h"

namespace {

constexpr auto kTimeoutSeconds = 20;
// Enough 19-byte lines to fill many buffers, each ending at another place in a
// line.
constexpr auto kMovePairs = 32768;
constexpr auto kFirstPicture = "first.tif";
constexpr auto kSecondPicture = "second.tif";
// The bytes gman reads from a scene source at a time.
constexpr auto kBlockBytes = std::size_t{1} << 16;
// Each is text that cutScene holds once, '|' marking where a block is to end:
// in a word, in a string's escape, between two halves that are each a number,
// in a comment before what would be a request, and either side of a '['.
constexpr auto kCuts = std::array{
    R"(Trans|late 0 0 5.25)",       R"("fi\1|54e")",  R"(5.|25)",
    R"(# aside: |Translate 1 0 0)", R"("fov" [|40])", R"("fov" |[40])",
};

std::string scene(std::string_view picture, std::string_view placement) {
  return std::format(R"(Display "{}" "file" "rgb"
Format 64 48 1
Projection "perspective" "fov" [40]
{}WorldBegin
LightSource "ambientlight" 1 "intensity" [1]
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)",
                     picture, placement);
}

std::string shortScene() { return scene(kFirstPicture, "Translate 0 0 5\n"); }

// The short scene, moves that cancel exactly, then the same picture again: a
// byte lost or repeated anywhere between them changes what is drawn or printed.
std::string longScene() {
  auto text = shortScene();
  for (auto pair = 0; pair < kMovePairs; ++pair) {
    text += "Translate 0.25 0 0\nTranslate -.25 0 0\n";
  }
  return text + scene(kSecondPicture, "");
}

std::string cutScene() {
  return std::format(R"(Display "{}" "fi\154e" "rgb"
Format 64 48 1
Projection "perspective" "fov" [40]
Translate 0 0 5.25
# aside: Translate 1 0 0
WorldBegin
LightSource "ambientlight" 1 "intensity" [1]
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)",
                     kFirstPicture);
}

std::string slurp(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto bytes = std::ostringstream();
  bytes << in.rdbuf();
  return bytes.str();
}

void writeFile(std::string const& path, std::string_view bytes) {
  auto out = std::ofstream(path, std::ios::binary);
  out << bytes;
  out.close();
  check(out.good(), "writes " + path);
}

struct CloseGzip {
  void operator()(gzFile file) const { gzclose(file); }
};

std::string writeGzip(std::string const& path, std::string const& text) {
  {
    auto const out = std::unique_ptr<std::remove_pointer_t<gzFile>, CloseGzip>(gzopen(path.c_str(), "wb"));
    auto const size = static_cast<unsigned>(text.size());
    check(out && gzwrite(out.get(), text.data(), size) == static_cast<int>(size), "writes " + path);
  }
  return slurp(path);
}

GMANRunResult run(std::string const& program, std::vector<std::string> const& arguments) {
  std::remove(kFirstPicture);
  std::remove(kSecondPicture);
  auto options = GMANRunOptions();
  options.timeoutSeconds = kTimeoutSeconds;
  return runGman(program, arguments, options);
}

enum class Pictures { first, both };

void checkDraws(GMANRunResult const& result, std::string const& what, std::string const& reference, Pictures pictures) {
  check(result.exitStatus == 0, what + " exits 0");
  check(result.output.empty(), what + " prints nothing");
  check(slurp(kFirstPicture) == reference, what + " draws the first picture");
  if (pictures == Pictures::both) {
    check(slurp(kSecondPicture) == reference, what + " draws the second picture");
  }
}

bool hasLine(std::string const& output, std::string const& line) {
  return ("\n" + output).find("\n" + line + "\n") != std::string::npos;
}

// The line number of the output line "<file>:<number>: <error>", or 0 when the
// output holds none.
int errorLine(std::string const& output, std::string const& file, std::string const& error) {
  auto const before = file + ":";
  auto const after = ": " + error;
  auto lines = std::istringstream(output);
  for (auto line = std::string(); std::getline(lines, line);) {
    if (line.size() <= before.size() + after.size() || !line.starts_with(before) || !line.ends_with(after)) {
      continue;
    }
    auto const* const last = line.data() + line.size() - after.size();
    auto number = 0;
    auto const [end, status] = std::from_chars(line.data() + before.size(), last, number);
    if (status == std::errc() && end == last) {
      return number;
    }
  }
  return 0;
}

std::string readError(std::string_view path, std::string_view reason) {
  return std::format("ERROR: RIE_BADFILE -- GMANRIBParse: cannot read \"{}\": {}", path, reason);
}

// Windows refuses to open a directory; elsewhere it opens and cannot be read.
std::string directoryError(std::string_view path) {
#ifdef _WIN32
  return std::format("ERROR: RIE_NOFILE -- GMANRIBParse: cannot open \"{}\"", path);
#else
  return readError(path, "Is a directory");
#endif
}

void checkDamagedGzips(std::string const& gman, std::string const& reference, std::string const& shortGzip,
                       std::string const& longGzip) {
  writeFile("notrailer.rib.gz", shortGzip.substr(0, shortGzip.size() - 4));
  auto const noTrailer = run(gman, {"notrailer.rib.gz"});
  check(noTrailer.exitStatus == 1, "a gzip without its last 4 bytes exits 1");
  check(slurp(kFirstPicture) == reference, "a gzip without its last 4 bytes draws its picture");
  check(errorLine(noTrailer.output, "notrailer.rib.gz", readError("notrailer.rib.gz", "unexpected end of file")) == 9,
        "a gzip without its last 4 bytes reports the read error at its last line");

  writeFile("half.rib.gz", longGzip.substr(0, longGzip.size() / 2));
  auto const half = run(gman, {"half.rib.gz"});
  check(half.exitStatus == 1, "half a gzip exits 1");
  check(slurp(kFirstPicture) == reference, "half a gzip draws the picture before the cut");
  check(!std::filesystem::exists(kSecondPicture), "half a gzip draws no picture after the cut");
  check(errorLine(half.output, "half.rib.gz", readError("half.rib.gz", "unexpected end of file")) > 9,
        "half a gzip reports the read error at the line of the cut");

  auto badSum = shortGzip;
  badSum[badSum.size() - 8] ^= 1;
  writeFile("badsum.rib.gz", badSum);
  auto const bad = run(gman, {"badsum.rib.gz"});
  check(bad.exitStatus == 1, "a gzip with a wrong checksum exits 1");
  check(bad.output.find(readError("badsum.rib.gz", "incorrect data check") + "\n") != std::string::npos,
        "a gzip with a wrong checksum reports the read error");
}

void checkGzipArchives(std::string const& gman, std::string const& reference, std::string const& longGzip) {
  auto const rest = scene(kSecondPicture, "");
  writeFile("whole.rib", "ReadArchive \"short.rib.gz\"\n" + rest);
  checkDraws(run(gman, {"whole.rib"}), "a gzip'd archive and the scene after it", reference, Pictures::both);

  writeFile("cutarchive.rib.gz", longGzip.substr(0, longGzip.size() / 2));
  writeFile("broken.rib", "ReadArchive \"cutarchive.rib.gz\"\n" + rest);
  auto const broken = run(gman, {"broken.rib"});
  check(broken.exitStatus == 1, "half a gzip'd archive exits 1");
  check(slurp(kFirstPicture) == reference, "half a gzip'd archive draws the picture before the cut");
  check(!std::filesystem::exists(kSecondPicture), "half a gzip'd archive draws no picture after the cut");
  check(errorLine(broken.output, "./cutarchive.rib.gz", readError("./cutarchive.rib.gz", "unexpected end of file")) > 9,
        "half a gzip'd archive reports the read error at the archive's line of the cut");
}

void checkDirectories(std::string const& gman) {
  std::filesystem::create_directories("textures");
  std::filesystem::create_directories("folder.rib");

  for (auto const* const path : {".", "..", "textures", "folder.rib"}) {
    auto const result = run(gman, {path});
    auto const what = std::format("gman {}", path);
    check(result.exitStatus == 1, what + " exits 1");
    check(hasLine(result.output, directoryError(path)), what + " reports the directory");
  }

  for (auto const* const path : {".", "..", "textures"}) {
    writeFile("archive.rib", std::format("ReadArchive \"{}\"\n", path));
    auto const result = run(gman, {"archive.rib"});
    auto const what = std::format("ReadArchive \"{}\"", path);
    check(result.exitStatus == 1, what + " exits 1");
    check(errorLine(result.output, "archive.rib", directoryError(std::format("./{}", path))) == 1,
          what + " reports the directory");
  }
}

#ifndef _WIN32

constexpr auto kPipe = "scene.pipe";

// Runs in the forked child, so it calls only async-signal-safe functions. The
// alarm ends a writer whose pipe is never read.
[[noreturn]] void feedPipe(std::string const& bytes) {
  alarm(kTimeoutSeconds);
  auto const out = open(kPipe, O_WRONLY);
  auto sent = std::size_t{0};
  while (sent < bytes.size()) {
    auto const count = write(out, bytes.data() + sent, bytes.size() - sent);
    if (count <= 0) {
      _exit(1);
    }
    sent += static_cast<std::size_t>(count);
  }
  _exit(0);
}

void checkNamedPipe(std::string const& gman, std::string const& bytes, std::string const& what,
                    std::string const& reference, Pictures pictures) {
  std::remove(kPipe);
  auto const made = mkfifo(kPipe, 0600) == 0;
  check(made, what + " has its pipe");
  if (!made) {
    return;
  }
  auto const writer = fork();
  if (writer == 0) {
    feedPipe(bytes);
  }
  check(writer > 0, what + " has its writer");
  if (writer > 0) {
    checkDraws(run(gman, {kPipe}), what, reference, pictures);
    waitpid(writer, nullptr, 0);
  }
  // A recursive grep of the build tree can hang on a named pipe.
  std::remove(kPipe);
}

void checkStandardInput(std::string const& gman, std::string const& reference) {
  // The runner kills only sh, so a CPU limit ends a gman that spins behind it.
  auto const limit = std::format("ulimit -t {}; ", kTimeoutSeconds);
  auto const fromPipe = limit + R"(cat "$1" | "$0" /dev/stdin)";
  auto const fromFile = limit + R"(exec "$0" /dev/stdin < "$1")";

  checkDraws(run("/bin/sh", {"-c", fromPipe, gman, "short.rib"}), "/dev/stdin from a pipe, short,", reference,
             Pictures::first);
  checkDraws(run("/bin/sh", {"-c", fromPipe, gman, "long.rib"}), "/dev/stdin from a pipe, long,", reference,
             Pictures::both);
  checkDraws(run("/bin/sh", {"-c", fromFile, gman, "short.rib"}), "/dev/stdin from a file", reference, Pictures::first);
}

#endif

// Draws scene with spaces ahead of it, so that the first block ends where cut
// marks it, from each kind of source.
void checkBlockCut(std::string const& gman, std::string const& scene, std::string_view cut,
                   std::string const& reference) {
  auto const what = std::format("a block ending at {}", cut);
  auto const bar = cut.find('|');
  auto const before = std::string(cut.substr(0, bar));
  auto const after = std::string(cut.substr(bar + 1));
  auto const at = scene.find(before + after);
  auto const once = at != std::string::npos && scene.rfind(before + after) == at;
  check(once, what + ": the scene holds it once");
  if (!once) {
    return;
  }
  auto const padded = std::string(kBlockBytes - at - before.size(), ' ') + scene;
  check(padded.substr(0, kBlockBytes).ends_with(before) && padded.substr(kBlockBytes).starts_with(after),
        what + ": the block ends there");

  writeFile("cut.rib", padded);
  checkDraws(run(gman, {"cut.rib"}), what + ", a file,", reference, Pictures::first);
  writeGzip("cut.rib.gz", padded);
  checkDraws(run(gman, {"cut.rib.gz"}), what + ", gzip'd,", reference, Pictures::first);
#ifndef _WIN32
  checkNamedPipe(gman, padded, what + ", a named pipe,", reference, Pictures::first);
#endif
}

void checkBlockCuts(std::string const& gman) {
  auto const scene = cutScene();
  writeFile("uncut.rib", scene);
  auto const uncut = run(gman, {"uncut.rib"});
  auto const reference = slurp(kFirstPicture);
  check(!reference.empty(), "the uncut scene draws a picture");
  checkDraws(uncut, "the uncut scene", reference, Pictures::first);

  for (auto const* const cut : kCuts) {
    checkBlockCut(gman, scene, cut, reference);
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  auto const gman = std::string(argv[1]);

  writeFile("short.rib", shortScene());
  writeFile("long.rib", longScene());
  auto const shortGzip = writeGzip("short.rib.gz", shortScene());
  auto const longGzip = writeGzip("long.rib.gz", longScene());

  auto const plain = run(gman, {"short.rib"});
  auto const reference = slurp(kFirstPicture);
  check(!reference.empty(), "the short scene draws a picture");
  checkDraws(plain, "the short scene", reference, Pictures::first);

  checkDraws(run(gman, {"long.rib"}), "the long scene", reference, Pictures::both);
  checkDraws(run(gman, {"long.rib.gz"}), "the long scene, gzip'd,", reference, Pictures::both);

  checkDamagedGzips(gman, reference, shortGzip, longGzip);
  checkGzipArchives(gman, reference, longGzip);
  checkDirectories(gman);
  checkBlockCuts(gman);

#ifndef _WIN32
  checkNamedPipe(gman, shortScene(), "a named pipe, short,", reference, Pictures::first);
  checkNamedPipe(gman, longScene(), "a named pipe, long,", reference, Pictures::both);
  checkNamedPipe(gman, longGzip, "a named pipe, long and gzip'd,", reference, Pictures::both);
  checkStandardInput(gman, reference);
#endif

  return checkSummary("every scene source reads as a stream");
}
