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
set<string> muted;
void publish() {
  string a = "USERS", b = "ROOMS";
  for (auto &[u, r] : users)
    a += "\t" + u + "@" + r;
  for (auto &[r, c] : rooms)
    b += "\t" + r + " " + (c.pid > 0 ? to_string(c.pid) : "Closed");
  line(1, a);
  line(1, b);
  for (auto &u : muted)
    line(1, "MOD\t" + u + "\tMuted");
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
// Only the supervisor's inherited pipe accepts moderation commands.

void admin(string packet) {
  auto v = split(packet);
  if (v.size() != 2)
    return;
  auto key = v[1];
  if (v[0] == "ANNOUNCE") {
    for (auto &[name, r] : users)
      deliver(name, "NOTICE\t" + key);
  } else if (v[0] == "MUTE" && users.count(key)) {
    if (!muted.erase(key))
      muted.insert(key);
    deliver(key, muted.count(key) ? "INFO\tYou have been muted"
                                  : "INFO\tYou can send again");
    line(1, "MOD\t" + key + "\t" + (muted.count(key) ? "Muted" : "Active"));
  } else if (v[0] == "KICK" && users.count(key)) {
    deliver(key, "DISCONNECTED");
    users.erase(key);
    muted.erase(key);
    publish();
  } else if (v[0] == "FAULT" && rooms.count(key) && rooms.at(key).pid > 0) {
    kill(rooms.at(key).pid, SIGKILL);
  } else if (v[0] == "RECOVER" && rooms.count(key) && rooms.at(key).pid < 0) {
    rooms[key] = spawnChild({"./room_worker", key});
    for (auto &[name, r] : users)
      if (r == key)
        deliver(name, "INFO\tRoom restored: " + key);
    publish();
  } else {
    line(1, "LOG\tInvalid selection or state");
    return;
  }
  line(1, "LOG\tAdmin " + v[0] + " " + key);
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
    muted.erase(u);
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
  if (muted.count(u)) {
    deliver(u, "INFO\tSending blocked by moderator");
    return;
  }
  if (op == "DM" && v.size() == 4) {
    if (!users.count(v[2])) {
      deliver(u, "INFO\tRecipient offline");
      return;
    }
    string msg = "DM\t" + u + "\t" + v[2] + "\t" + v[3];
    if (!sendTo("/tmp/chat_out_" + v[2], msg)) {
      deliver(u, "INFO\tDirect delivery failed");
      return;
    }
    if (u != v[2])
      deliver(u, msg);
    line(1, "DIRECT\t" + u + "\t" + v[2]);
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
  Reader control;
  while (running()) {
    string s;
    bool got = messageQueue.pop(s);
    {
      Guard lock(tables);
      if (changed)
        collect();
      if (ready(0, 0))
        control.readSome(0, admin);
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
