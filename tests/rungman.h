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
 * Runs the gman binary out of process: no shell and no PATH search, the
 * executable at the path given, in workingDirectory when that is set. Each
 * argument arrives in the child's argv unchanged. The child's stdin is the
 * null device (/dev/null, NUL); its stdout and stderr are captured per
 * GMANRunOptions::capture through one pipe, the uncaptured stream going
 * to the null device so combined output is in the order the child wrote.
 *
 * With timeoutSeconds > 0, one deadline measured from the start of the
 * child bounds both reading the pipe and waiting for exit; past it the
 * runner kills the child, waits for it and returns timedOut true, crashed
 * false, exitStatus -1. timeoutSeconds 0 waits without a bound. Every path
 * waits for the child and closes every descriptor or handle the runner
 * opened.
 *
 * POSIX: fork and exec. exitStatus is WEXITSTATUS after a normal exit,
 * else -1. A failed chdir or exec in the child exits 127; a failed pipe or
 * fork returns the default result. crashed is true when a signal the
 * runner did not send ended the child, or when reaping it failed outright.
 * The runner kills with SIGKILL.
 *
 * Windows: CreateProcess. exitStatus is the child's exit code, else -1 when
 * crashed. crashed is true when the exit code is an NTSTATUS error
 * (0xC0000000 and above), which is how Windows reports an unhandled
 * exception, or when waiting on the child fails. A failed CreateProcess
 * returns exitStatus 127; a failed pipe or null device returns the default
 * result. The child inherits only the pipe's write end and the null-device
 * handles, so end of file arrives on the pipe when the child exits, and a
 * crash in it ends it without a dialog. The runner kills with
 * TerminateProcess.
 */

#pragma once

#include <chrono>
#include <string>
#include <vector>

struct GMANRunOptions {
  enum class Capture { combined, stdoutOnly, stderrOnly };
  Capture capture = Capture::combined;
  std::string workingDirectory; // empty: the caller's cwd
  int timeoutSeconds = 0;       // 0: no limit
};

struct GMANRunResult {
  int exitStatus = -1;
  bool crashed = false;
  bool timedOut = false;
  std::string output;
};

namespace gmanrungmandetail {

using Clock = std::chrono::steady_clock;

} // namespace gmanrungmandetail

#ifdef _WIN32

#include <algorithm>
#include <cstddef>
#include <memory>
#include <type_traits>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef far
#undef near

namespace gmanrungmandetail {

struct HandleCloser {
  void operator()(void* handle) const { CloseHandle(handle); }
};

using Handle = std::unique_ptr<void, HandleCloser>;

struct AttributeListDeleter {
  void operator()(LPPROC_THREAD_ATTRIBUTE_LIST list) const { DeleteProcThreadAttributeList(list); }
};

using AttributeList = std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, AttributeListDeleter>;

// An inheritable handle to the null device; empty when the open fails.
inline Handle openNullDevice(DWORD access) {
  auto security = SECURITY_ATTRIBUTES{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  auto* const device = CreateFileA("NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
  if (device == INVALID_HANDLE_VALUE) {
    return Handle();
  }
  return Handle(device);
}

struct Pipe {
  Handle read;
  Handle write;
};

// Opens a pipe whose write end the child can inherit and whose read end it
// cannot. The buffer is large enough that a child rarely waits on the
// reader's polling.
inline bool openPipe(Pipe& pipe) {
  constexpr auto kBufferBytes = DWORD{1} << 20;
  auto security = SECURITY_ATTRIBUTES{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  auto readEnd = HANDLE(nullptr);
  auto writeEnd = HANDLE(nullptr);
  if (!CreatePipe(&readEnd, &writeEnd, &security, kBufferBytes)) {
    return false;
  }
  pipe.read.reset(readEnd);
  pipe.write.reset(writeEnd);
  return SetHandleInformation(pipe.read.get(), HANDLE_FLAG_INHERIT, 0) != 0;
}

// The child's standard handles and the whole set of handles it inherits.
struct ChildStreams {
  HANDLE input;
  HANDLE output;
  HANDLE error;
  std::vector<HANDLE> inherited;
};

inline ChildStreams wireStreams(GMANRunOptions::Capture capture, HANDLE pipeWrite, HANDLE nullInput,
                                HANDLE nullOutput) {
  auto streams = ChildStreams{nullInput, pipeWrite, pipeWrite, {pipeWrite, nullInput}};
  switch (capture) {
  case GMANRunOptions::Capture::combined:
    break;
  case GMANRunOptions::Capture::stdoutOnly:
    streams.error = nullOutput;
    streams.inherited.push_back(nullOutput);
    break;
  case GMANRunOptions::Capture::stderrOnly:
    streams.output = nullOutput;
    streams.inherited.push_back(nullOutput);
    break;
  }
  return streams;
}

// The argument quoted so the Microsoft C runtime splits it back out
// unchanged, a space, a quote or a trailing backslash included.
inline std::string quoteArgument(std::string const& argument) {
  if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string::npos) {
    return argument;
  }
  auto quoted = std::string("\"");
  for (auto at = argument.begin();; ++at) {
    auto backslashes = std::size_t{0};
    while (at != argument.end() && *at == '\\') {
      ++at;
      ++backslashes;
    }
    if (at == argument.end()) {
      quoted.append(backslashes * 2, '\\');
      break;
    }
    if (*at == '"') {
      quoted.append(backslashes * 2 + 1, '\\');
    } else {
      quoted.append(backslashes, '\\');
    }
    quoted.push_back(*at);
  }
  quoted.push_back('"');
  return quoted;
}

inline char const* directoryArgument(std::string const& workingDirectory) {
  if (workingDirectory.empty()) {
    return nullptr;
  }
  return workingDirectory.c_str();
}

enum class Launch { started, setupFailed, startFailed };

// Starts gman at the path given, with no shell and no PATH search. The child
// inherits the handles in streams.inherited and no others, and an unhandled
// exception in it ends it without a dialog.
inline Launch launch(std::string const& gman, std::vector<std::string> const& args, std::string const& workingDirectory,
                     ChildStreams const& streams, Handle& process) {
  auto commandLine = quoteArgument(gman);
  for (auto const& arg : args) {
    commandLine += ' ';
    commandLine += quoteArgument(arg);
  }

  auto attributeBytes = SIZE_T{0};
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
  auto attributeStorage = std::vector<std::byte>(attributeBytes);
  auto* const attributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
  if (!InitializeProcThreadAttributeList(attributeList, 1, 0, &attributeBytes)) {
    return Launch::setupFailed;
  }
  const auto attributes = AttributeList(attributeList);
  auto inherited = streams.inherited;
  if (!UpdateProcThreadAttribute(attributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                 inherited.size() * sizeof(HANDLE), nullptr, nullptr)) {
    return Launch::setupFailed;
  }

  auto startup = STARTUPINFOEXA();
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = streams.input;
  startup.StartupInfo.hStdOutput = streams.output;
  startup.StartupInfo.hStdError = streams.error;
  startup.lpAttributeList = attributeList;

  constexpr auto kNoDialogs = UINT{SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX};
  auto info = PROCESS_INFORMATION();
  const auto previousErrorMode = SetErrorMode(kNoDialogs);
  const auto created = CreateProcessA(gman.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                                      directoryArgument(workingDirectory), &startup.StartupInfo, &info);
  SetErrorMode(previousErrorMode);
  if (!created) {
    return Launch::startFailed;
  }
  const auto threadHandle = Handle(info.hThread);
  process.reset(info.hProcess);
  return Launch::started;
}

// Reads the pipe until its write end closes or the deadline passes. Returns
// false on timeout.
inline bool readUntilEofOrDeadline(HANDLE pipeRead, Clock::time_point deadline, bool bounded, std::string& output) {
  char buf[4096];
  for (;;) {
    if (bounded && Clock::now() >= deadline) {
      return false;
    }
    auto available = DWORD{0};
    if (!PeekNamedPipe(pipeRead, nullptr, 0, nullptr, &available, nullptr)) {
      return true;
    }
    if (available == 0) {
      Sleep(1);
      continue;
    }
    auto count = DWORD{0};
    if (!ReadFile(pipeRead, buf, std::min<DWORD>(available, sizeof(buf)), &count, nullptr) || count == 0) {
      return true;
    }
    output.append(buf, count);
  }
}

enum class WaitOutcome { exited, timedOut, failed };

// Waits for the child to exit, bounding the wait by the deadline when
// bounded. Returns timedOut with the child still running, for the caller to
// terminate and wait for.
inline WaitOutcome waitUntilExitOrDeadline(HANDLE process, Clock::time_point deadline, bool bounded, DWORD& exitCode) {
  auto milliseconds = DWORD{INFINITE};
  if (bounded) {
    milliseconds = 0;
    const auto remaining = deadline - Clock::now();
    if (remaining > Clock::duration::zero()) {
      milliseconds = static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count()) + 1;
    }
  }
  switch (WaitForSingleObject(process, milliseconds)) {
  case WAIT_OBJECT_0:
    if (!GetExitCodeProcess(process, &exitCode)) {
      return WaitOutcome::failed;
    }
    return WaitOutcome::exited;
  case WAIT_TIMEOUT:
    return WaitOutcome::timedOut;
  default:
    return WaitOutcome::failed;
  }
}

// Windows reports an unhandled exception as an NTSTATUS error code, which has
// its top two bits set.
inline bool endedInException(DWORD exitCode) {
  constexpr auto kNtStatusError = DWORD{0xC0000000};
  return exitCode >= kNtStatusError;
}

// Terminates and waits for the process, marking result timed out.
inline GMANRunResult killAndReportTimeout(HANDLE process, GMANRunResult result) {
  TerminateProcess(process, 1);
  WaitForSingleObject(process, INFINITE);
  result.timedOut = true;
  return result;
}

} // namespace gmanrungmandetail

inline GMANRunResult runGman(std::string const& gman, std::vector<std::string> const& args,
                             GMANRunOptions const& options = {}) {
  using namespace gmanrungmandetail;

  auto result = GMANRunResult();

  auto pipe = Pipe();
  if (!openPipe(pipe)) {
    return result;
  }
  const auto nullInput = openNullDevice(GENERIC_READ);
  const auto nullOutput = openNullDevice(GENERIC_WRITE);
  if (nullInput == nullptr || nullOutput == nullptr) {
    return result;
  }

  auto process = Handle();
  const auto streams = wireStreams(options.capture, pipe.write.get(), nullInput.get(), nullOutput.get());
  const auto launched = launch(gman, args, options.workingDirectory, streams, process);
  pipe.write.reset();
  if (launched == Launch::setupFailed) {
    return result;
  }
  if (launched == Launch::startFailed) {
    result.exitStatus = 127;
    return result;
  }

  const auto deadline = Clock::now() + std::chrono::seconds(options.timeoutSeconds);
  const auto bounded = options.timeoutSeconds > 0;

  const auto readComplete = readUntilEofOrDeadline(pipe.read.get(), deadline, bounded, result.output);
  if (!readComplete) {
    return killAndReportTimeout(process.get(), result);
  }

  auto exitCode = DWORD{0};
  switch (waitUntilExitOrDeadline(process.get(), deadline, bounded, exitCode)) {
  case WaitOutcome::exited:
    if (endedInException(exitCode)) {
      result.crashed = true;
    } else {
      result.exitStatus = static_cast<int>(exitCode);
    }
    return result;
  case WaitOutcome::timedOut:
    return killAndReportTimeout(process.get(), result);
  case WaitOutcome::failed:
    result.crashed = true;
    return result;
  }
  return result;
}

#else

#include <cerrno>
#include <cstddef>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace gmanrungmandetail {

// Redirects the child's stdin to /dev/null and its stdout/stderr per
// capture, dropping the uncaptured stream on /dev/null. Async-signal-safe:
// runs between fork and exec.
inline void redirectChildStreams(int pipeWriteFd, GMANRunOptions::Capture capture) {
  const auto nullIn = open("/dev/null", O_RDONLY);
  dup2(nullIn, STDIN_FILENO);
  close(nullIn);

  switch (capture) {
  case GMANRunOptions::Capture::combined:
    dup2(pipeWriteFd, STDOUT_FILENO);
    dup2(pipeWriteFd, STDERR_FILENO);
    break;
  case GMANRunOptions::Capture::stdoutOnly: {
    dup2(pipeWriteFd, STDOUT_FILENO);
    const auto nullOut = open("/dev/null", O_WRONLY);
    dup2(nullOut, STDERR_FILENO);
    close(nullOut);
    break;
  }
  case GMANRunOptions::Capture::stderrOnly: {
    dup2(pipeWriteFd, STDERR_FILENO);
    const auto nullOut = open("/dev/null", O_WRONLY);
    dup2(nullOut, STDOUT_FILENO);
    close(nullOut);
    break;
  }
  }
  close(pipeWriteFd);
}

// The child execs gman, or calls _exit(127) when chdir or exec fails.
[[noreturn]] inline void execChild(int pipeReadFd, int pipeWriteFd, std::string const& workingDirectory,
                                   GMANRunOptions::Capture capture, char* const* argv) {
  close(pipeReadFd);
  redirectChildStreams(pipeWriteFd, capture);

  if (!workingDirectory.empty() && chdir(workingDirectory.c_str()) != 0) {
    _exit(127);
  }
  execv(argv[0], argv);
  _exit(127);
}

// Reads the pipe until EOF or the deadline. Returns false on timeout.
inline bool readUntilEofOrDeadline(int pipeReadFd, Clock::time_point deadline, bool bounded, std::string& output) {
  char buf[4096];
  for (;;) {
    if (bounded) {
      auto const remaining = deadline - Clock::now();
      if (remaining <= Clock::duration::zero()) {
        return false;
      }
      auto const remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(remaining).count();
      auto pfd = pollfd{pipeReadFd, POLLIN, 0};
      const auto rc = poll(&pfd, 1, static_cast<int>(remainingMs) + 1);
      if (rc == 0) {
        return false;
      }
      if (rc < 0) {
        if (errno == EINTR) {
          continue;
        }
        return true;
      }
    }
    const auto n = read(pipeReadFd, buf, sizeof(buf));
    if (n > 0) {
      output.append(buf, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0) {
      return true;
    }
    if (errno == EINTR) {
      continue;
    }
    return true;
  }
}

enum class WaitOutcome { exited, timedOut, failed };

// Reaps the child, bounding the wait by the deadline when bounded.
// Returns timedOut with the child unreaped, for the caller to kill and
// reap; returns failed when waitpid itself could not reap the child
// (ECHILD or another error surviving an EINTR retry).
inline WaitOutcome waitUntilExitOrDeadline(pid_t pid, Clock::time_point deadline, bool bounded, int& status) {
  if (!bounded) {
    for (;;) {
      const auto r = waitpid(pid, &status, 0);
      if (r == pid) {
        return WaitOutcome::exited;
      }
      if (r < 0 && errno == EINTR) {
        continue;
      }
      return WaitOutcome::failed;
    }
  }
  for (;;) {
    const auto r = waitpid(pid, &status, WNOHANG);
    if (r == pid) {
      return WaitOutcome::exited;
    }
    if (Clock::now() >= deadline) {
      return WaitOutcome::timedOut;
    }
    usleep(1000);
  }
}

// Kills and reaps pid, marking result timed out.
inline GMANRunResult killAndReportTimeout(pid_t pid, GMANRunResult result) {
  kill(pid, SIGKILL);
  auto status = 0;
  waitpid(pid, &status, 0);
  result.timedOut = true;
  return result;
}

} // namespace gmanrungmandetail

inline GMANRunResult runGman(std::string const& gman, std::vector<std::string> const& args,
                             GMANRunOptions const& options = {}) {
  using namespace gmanrungmandetail;

  auto result = GMANRunResult();

  auto argv = std::vector<char*>();
  argv.push_back(const_cast<char*>(gman.c_str()));
  for (auto const& arg : args) {
    argv.push_back(const_cast<char*>(arg.c_str()));
  }
  argv.push_back(nullptr);

  int pipeFds[2];
  if (pipe(pipeFds) != 0) {
    return result;
  }

  const auto pid = fork();
  if (pid < 0) {
    close(pipeFds[0]);
    close(pipeFds[1]);
    return result;
  }

  auto const deadline = Clock::now() + std::chrono::seconds(options.timeoutSeconds);
  const auto bounded = options.timeoutSeconds > 0;

  if (pid == 0) {
    execChild(pipeFds[0], pipeFds[1], options.workingDirectory, options.capture, argv.data());
  }
  close(pipeFds[1]);

  const auto readComplete = readUntilEofOrDeadline(pipeFds[0], deadline, bounded, result.output);
  close(pipeFds[0]);

  if (!readComplete) {
    return killAndReportTimeout(pid, result);
  }

  auto status = 0;
  switch (waitUntilExitOrDeadline(pid, deadline, bounded, status)) {
  case WaitOutcome::exited:
    if (WIFEXITED(status)) {
      result.exitStatus = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      result.crashed = true;
    }
    return result;
  case WaitOutcome::timedOut:
    return killAndReportTimeout(pid, result);
  case WaitOutcome::failed:
    result.crashed = true;
    return result;
  }
  return result;
}

#endif
