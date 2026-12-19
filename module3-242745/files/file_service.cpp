#include "../common.hpp"
struct Job {
  string id, from, to, path, base, part, target;
  long long size = 0, bytes = 0;
  Child child;
  bool cancelled = false;
};
map<string, Job> active;
deque<Job> pending;
mutex table;
sem_t capacity;
volatile sig_atomic_t cancelNext = 0;
int req, doneFd;
void report(const Job &j, string status) {
  line(1, "XFER\t" + j.id + "\t" + j.from + "\t" + j.to + "\t" + j.base + "\t" +
              to_string(j.bytes) + "\t" + to_string(j.size) + "\t" + status);
}
void enqueue(string packet) {
  auto v = split(packet);
  if (v.size() != 5 || v[0] != "FILE" || !valid(v[1]) || !valid(v[2]) ||
      !valid(v[3]))
    return;
  Job j;
  j.from = v[1];
  j.to = v[2];
  j.id = v[3];
  j.path = v[4];
  j.base = fs::path(j.path).filename().string();
  struct stat st;
  if (lstat(j.path.c_str(), &st) || !S_ISREG(st.st_mode) ||
      j.base.size() > 200) {
    report(j, "Invalid file");
    return;
  }
  j.size = st.st_size;
  string dir = "data/inbox/" + j.to + "/";
  error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    report(j, "Inbox error");
    return;
  }
  j.part = dir + ".part-" + j.id;
  j.target = dir + j.base;
  Guard lock(table);
  if (active.count(j.id) || pending.size() >= 100) {
    report(j, "Rejected");
    return;
  }
  pending.push_back(j);
  report(j, "Queued");
}
void *dispatch(void *) {
  Reader r;
  while (running()) {
    if (ready(req, 15))
      r.readSome(req, enqueue);
    Guard lock(table);
    while (running() && !pending.empty() && !sem_trywait(&capacity)) {
      Job j = move(pending.front());
      pending.pop_front();
      j.child = spawnChild({"./xfer_worker", j.path, j.part});
      close(j.child.in);
      active[j.id] = j;
      report(j, "Sending");
    }
  }
  return nullptr;
}
void cancel(Job &j) {
  if (!j.cancelled) {
    j.cancelled = true;
    kill(j.child.pid, SIGTERM);
  }
}
void *monitor(void *) {
  for (;;) {
    usleep(10000);
    Guard lock(table);
    if (!running() && active.empty())
      break;
    if (cancelNext) {
      cancelNext = 0;
      for (auto &[id, j] : active)
        if (!j.cancelled) {
          cancel(j);
          break;
        }
    }
    for (auto it = active.begin(); it != active.end();) {
      auto &j = it->second;
      auto &c = j.child;
      if (!running())
        cancel(j);
      if (ready(c.out, 0))
        c.reader.readSome(c.out, [&](string s) {
          j.bytes = atoll(s.c_str());
          report(j, "Sending");
        });
      int status = 0;
      if (waitpid(c.pid, &status, WNOHANG) <= 0) {
        ++it;
        continue;
      }
      close(c.out);
      bool ok = !j.cancelled && WIFEXITED(status) && WEXITSTATUS(status) == 0;
      if (ok) {
        ok = link(j.part.c_str(), j.target.c_str()) == 0;
        if (!ok && errno == EEXIST) {
          j.base = j.id + "-" + j.base;
          j.target = "data/inbox/" + j.to + "/" + j.base;
          ok = link(j.part.c_str(), j.target.c_str()) == 0;
        }
      }
      unlink(j.part.c_str());
      if (ok) {
        j.bytes = j.size;
        if (!line(doneFd, "DONE\t" + j.to + "\t" + j.from + "\t" + j.base +
                              "\t" + to_string(j.size)))
          line(1, "ERROR\tNotification queue full");
      }
      report(j, ok ? "Complete" : j.cancelled ? "Cancelled" : "Failed");
      it = active.erase(it);
      sem_post(&capacity);
    }
  }
  return nullptr;
}
int main() {
  setup();
  signal(SIGUSR1, [](int) { cancelNext = 1; });
  try {
    req = fifo("/tmp/file_req");
    try {
      doneFd = fifo("/tmp/file_done");
    } catch (...) {
      unlink("/tmp/file_req");
      throw;
    }
  } catch (exception &e) {
    line(1, string("ERROR\t") + e.what());
    return 1;
  }
  sem_init(&capacity, 0, 2);
  auto a = startThread(dispatch, 256 * 1024), b = startThread(monitor);
  line(1, "READY");
  while (running())
    usleep(20000);
  stopping = true;
  pthread_join(a, nullptr);
  pthread_join(b, nullptr);
  close(req);
  close(doneFd);
  unlink("/tmp/file_req");
  unlink("/tmp/file_done");
  sem_destroy(&capacity);
}
