#include "../common.hpp"
int input;
Bounded messageQueue;
sem_t finished;
mutex tables;
map<string, string> users;
map<string, Child> rooms;
volatile sig_atomic_t changed = 0;
void *readFifo(void *) {
  Reader r;
  while (running())
    if (ready(input))
      r.readSome(input, [](string s) { messageQueue.put(s); });
  sem_post(&finished);
  return nullptr;
}
void deliver(string u, string text) {
  if (!sendTo("/tmp/chat_out_" + u, text))
    line(1, "LOG\tDelivery failed: " + u);
}
void publish() {
  string a = "USERS", b = "ROOMS";
  for (auto &[u, r] : users)
    a += "\t" + u + "@" + r;
  for (auto &[r, c] : rooms)
    b += "\t" + r + " " + (c.pid > 0 ? to_string(c.pid) : "Closed");
  line(1, a);
  line(1, b);
  for (auto &[u, r] : users) {
    deliver(u, a);
    deliver(u, b);
  }
}
void collect() {
  changed = 0;
  for (auto &[r, c] : rooms)
    if (c.pid > 0 && waitpid(c.pid, nullptr, WNOHANG) > 0) {
      close(c.in);
      close(c.out);
      c = {};
      line(1, "LOG\tClosed " + r);
      publish();
    }
}
void route(string s) {
  auto v = split(s);
  if (v.size() < 2 || !valid(v[1]))
    return;
  auto op = v[0], u = v[1];
  if (op == "JOIN" && v.size() == 3 && valid(v[2])) {
    auto &c = rooms[v[2]];
    if (c.pid < 0)
      c = spawnChild({"./room_worker", v[2]});
    users[u] = v[2];
    deliver(u, "INFO\tJoined " + v[2]);
    line(1, "LOG\t" + u + " joined " + v[2]);
    publish();
    return;
  }
  if (!users.count(u))
    return;
  if (op == "LEAVE") {
    users.erase(u);
    publish();
    return;
  }
  if (op == "LIST") {
    publish();
    return;
  }
  if (op == "PING") {
    deliver(u, "PONG");
    line(1, "LOG\tKeep-alive from " + u);
    return;
  }
  if (op == "DONE" && v.size() == 5) {
    deliver(u, "INFO\tReceived " + v[3] + " (" + v[4] + " bytes) from " + v[2]);
    return;
  }
  if (op != "MSG" || v.size() != 3)
    return;
  auto room = users[u];
  auto &c = rooms[room];
  if (c.pid < 0 || !line(c.in, u + "\t" + v[2]) || !ready(c.out, 1000)) {
    deliver(u, "INFO\tRoom unavailable. Join again.");
    return;
  }
  c.reader.readSome(c.out, [&](string text) {
    line(1, text);
    for (auto &[name, r] : users)
      if (r == room)
        deliver(name, text);
  });
}
void *router(void *) {
  while (running()) {
    string s;
    bool got = messageQueue.pop(s);
    {
      Guard lock(tables);
      if (changed)
        collect();
      if (got)
        route(s);
    }
    if (!got)
      usleep(3000);
  }
  return nullptr;
}
int main() {
  setup();
  signal(SIGCHLD, [](int) { changed = 1; });
  try {
    input = fifo("/tmp/chat_srv_in");
  } catch (exception &e) {
    line(1, string("ERROR\t") + e.what());
    return 1;
  }
  sem_init(&finished, 0, 0);
  startThread(readFifo, 0, true);
  auto t = startThread(router);
  line(1, "READY");
  while (running())
    usleep(20000);
  stopping = true;
  pthread_join(t, nullptr);
  while (sem_wait(&finished) && errno == EINTR) {
  }
  Guard lock(tables);
  for (auto &[u, r] : users)
    deliver(u, "DISCONNECTED");
  for (auto &[r, c] : rooms)
    if (c.pid > 0) {
      close(c.in);
      close(c.out);
      reap(c.pid);
    }
  close(input);
  unlink("/tmp/chat_srv_in");
  sem_destroy(&finished);
}
