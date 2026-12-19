#include "../common.hpp"
struct Job {
  chrono::steady_clock::time_point queued = chrono::steady_clock::now();
  string id, from, to, path, base, part, target;
  long long size = 0, bytes = 0;
  Child child;
  bool cancelled = false, held = false;
  int priority = 1;
  unsigned long order = 0;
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
string policy = "FIFO";
unsigned long admitted = 0;
void cancel(Job &j);
void control(string packet) {
  auto v = split(packet);
  if (v.size() != 2)
    return;
  Guard lock(table);
  if (v[0] == "POLICY" &&
      (v[1] == "FIFO" || v[1] == "SJF" || v[1] == "Priority")) {
    policy = v[1];
    line(1, "POLICY\t" + policy);
    return;
  }
  if (active.count(v[1])) {
    auto &j = active.at(v[1]);
    if (v[0] == "CANCEL")
      cancel(j);
    else if (v[0] == "HOLD" || v[0] == "RESUME") {
      if (line(j.child.in, v[0])) {
        j.held = v[0] == "HOLD";
        report(j, j.held ? "Held" : "Sending");
      }
    }
  } else if (v[0] == "CANCEL") {
    for (auto it = pending.begin(); it != pending.end(); ++it)
      if (it->id == v[1]) {
        report(*it, "Cancelled");
        pending.erase(it);
        break;
      }
  }
}
void enqueue(string packet) {
  auto v = split(packet);
  if ((v.size() != 5 && v.size() != 6) || v[0] != "FILE" || !valid(v[1]) ||
      !valid(v[2]) || !valid(v[3]))
    return;
  Job j;
  j.from = v[1];
  j.to = v[2];
  j.id = v[3];
  j.path = v[4];
  if (v.size() == 6)
    j.priority = clamp(atoi(v[5].c_str()), 0, 2);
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
  if (active.count(j.id) ||
      any_of(pending.begin(), pending.end(),
             [&](auto &x) { return x.id == j.id; }) ||
      pending.size() >= 100) {
    report(j, "Rejected");
    return;
  }
  pending.push_back(j);
  report(j, "Queued");
}
void admit() {
  Guard lock(table);
  while (running() && !pending.empty() && !sem_trywait(&capacity)) {
    auto pick = pending.begin();
    if (policy == "SJF")
      pick = min_element(pending.begin(), pending.end(),
                         [](auto &a, auto &b) { return a.size < b.size; });
    if (policy == "Priority")
      pick = max_element(pending.begin(), pending.end(), [](auto &a, auto &b) {
        return a.priority < b.priority;
      });
    Job j = move(*pick);
    pending.erase(pick);
    j.order = ++admitted;
    auto delay = chrono::duration_cast<chrono::milliseconds>(
                     chrono::steady_clock::now() - j.queued)
                     .count();
    line(1, "ADMIT\t" + j.id + "\t" + to_string(delay) + "\t" +
                to_string(j.order));
    j.child = spawnChild({"./xfer_worker", j.path, j.part});
    fcntl(j.child.in, F_SETFL, O_NONBLOCK);
    active[j.id] = j;
    report(j, j.held ? "Held" : "Sending");
  }
}
void *dispatch(void *) {
  Reader r, commands;
  while (running()) {
    if (ready(0, 0))
      commands.readSome(0, control);
    if (ready(req, 15))
      r.readSome(req, [](string packet) {
        enqueue(packet);
        admit();
      });
    admit();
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
      Job *first = nullptr;
      for (auto &[id, j] : active)
        if (!j.cancelled && (!first || j.order < first->order))
          first = &j;
      if (first)
        cancel(*first);
    }
    for (auto it = active.begin(); it != active.end();) {
      auto &j = it->second;
      auto &c = j.child;
      if (!running())
        cancel(j);
      if (ready(c.out, 0))
        c.reader.readSome(c.out, [&](string s) {
          j.bytes = atoll(s.c_str());
          report(j, j.held ? "Held" : "Sending");
        });
      int status = 0;
      if (waitpid(c.pid, &status, WNOHANG) <= 0) {
        ++it;
        continue;
      }
      close(c.in);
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
