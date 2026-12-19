#pragma once
#include <bits/stdc++.h>
#include <fcntl.h>
#include <poll.h>
#include <semaphore.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "extra-feature/process_group.hpp"
using namespace std;
namespace fs = std::filesystem;
using Guard = lock_guard<mutex>;
inline volatile sig_atomic_t interrupted = 0;
inline atomic<bool> stopping{false};
inline void setup() {
  umask(0077);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGINT, [](int) { interrupted = 1; });
  signal(SIGTERM, [](int) { interrupted = 1; });
}
inline bool running() { return !interrupted && !stopping; }
inline bool valid(const string &s) {
  return !s.empty() && s.size() <= 24 &&
         all_of(s.begin(), s.end(), [](unsigned char c) {
           return isalnum(c) || c == '_' || c == '-';
         });
}
inline vector<string> split(const string &s) {
  istringstream in(s);
  string part;
  vector<string> v;
  while (getline(in, part, '\t'))
    v.push_back(part);
  return v;
}
inline int fifo(const string &path) {
  if (mkfifo(path.c_str(), 0600))
    throw runtime_error("Cannot create " + path +
                        " (already running or stale FIFO)");
  int f = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
  if (f < 0) {
    unlink(path.c_str());
    throw runtime_error("FIFO open failed");
  }
  return f;
}
inline bool line(int fd, string s) {
  s += '\n';
  if (s.size() > 4096)
    return false;
  ssize_t n;
  do {
    n = write(fd, s.data(), s.size());
  } while (n < 0 && errno == EINTR);
  return n == (ssize_t)s.size();
}
inline bool sendTo(const string &path, const string &data) {
  int f = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (f < 0)
    return false;
  struct stat st;
  bool ok = !fstat(f, &st) && S_ISFIFO(st.st_mode) && st.st_uid == geteuid() &&
            line(f, data);
  close(f);
  return ok;
}
struct Reader {
  string buf;
  template <class F> bool readSome(int fd, F action) {
    char tmp[4096];
    auto n = read(fd, tmp, sizeof tmp);
    if (n <= 0)
      return n < 0 && (errno == EINTR || errno == EAGAIN);
    buf.append(tmp, n);
    size_t i;
    while ((i = buf.find('\n')) != string::npos) {
      string s = buf.substr(0, i);
      buf.erase(0, i + 1);
      action(s);
    }
    return buf.size() < 4096;
  }
};
inline bool ready(int fd, int ms = 25) {
  pollfd p{fd, POLLIN, 0};
  return poll(&p, 1, ms) > 0;
}
inline void reap(pid_t p) {
  if (p > 0)
    while (waitpid(p, nullptr, 0) < 0 && errno == EINTR) {
    }
}
struct Child {
  pid_t pid = -1;
  int in = -1, out = -1;
  Reader reader;
};
// Prepare arguments before fork. The child only uses async-signal-safe calls
// until exec.
inline Child spawnChild(vector<string> args, int group = -1) {
  int a[2], b[2];
  if (pipe2(a, O_CLOEXEC) || pipe2(b, O_CLOEXEC))
    throw runtime_error("pipe");
  vector<char *> argv;
  for (auto &s : args)
    argv.push_back(s.data());
  argv.push_back(nullptr);
  pid_t p = fork();
  if (!p) {
    if (group >= 0 && joinModules(0, group) < 0)
      _exit(126);
    dup2(a[0], 0);
    dup2(b[1], 1);
    execv(argv[0], argv.data());
    _exit(127);
  }
  close(a[0]);
  close(b[1]);
  if (p < 0) {
    close(a[1]);
    close(b[0]);
    throw runtime_error("fork");
  }
  if (group >= 0)
    joinModules(p, group);
  return {p, a[1], b[0], {}};
}
inline pthread_t startThread(void *(*fn)(void *), size_t stack = 0,
                             bool detached = false) {
  pthread_attr_t a;
  pthread_attr_init(&a);
  if (stack && pthread_attr_setstacksize(&a, stack))
    throw runtime_error("stack");
  if (detached)
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
  pthread_t t;
  if (pthread_create(&t, &a, fn, nullptr))
    throw runtime_error("pthread_create");
  pthread_attr_destroy(&a);
  return t;
}
struct Bounded {
  mutex m;
  sem_t slots;
  deque<string> q;
  Bounded() { sem_init(&slots, 0, 64); }
  ~Bounded() { sem_destroy(&slots); }
  bool put(string s) {
    while (running()) {
      if (!sem_trywait(&slots)) {
        Guard lock(m);
        q.push_back(move(s));
        return true;
      }
      usleep(2000);
    }
    return false;
  }
  bool pop(string &s) {
    Guard lock(m);
    if (q.empty())
      return false;
    s = move(q.front());
    q.pop_front();
    sem_post(&slots);
    return true;
  }
};
