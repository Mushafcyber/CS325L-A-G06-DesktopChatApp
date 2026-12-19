#pragma once
#include <unistd.h>
#include <signal.h>
// Both sides of fork set the group to avoid racing exec.
inline int joinModules(pid_t child, pid_t group) {
  return setpgid(child, group);
}
inline int signalModules(pid_t group, bool resume) {
  if (group <= 0) return -1;
  return killpg(group, resume ? SIGCONT : SIGSTOP);
}
