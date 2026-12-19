#include "../common.hpp"
string name, output;
int receiveFd, doneFd;
Child logger;
Bounded outgoing;
mutex historyMutex;
deque<string> historyBuffer;
volatile sig_atomic_t tick = 0;
void disconnectClient() {
  line(1, "DISCONNECTED");
  stopping = true;
}
void *sender(void *) {
  while (running()) {
    string s;
    if (tick) {
      tick = 0;
      s = "PING";
    } else if (!outgoing.pop(s)) {
      usleep(4000);
      continue;
    }
    auto pos = s.find('\t');
    string op = s.substr(0, pos);
    string packet =
        op + "\t" + name + (pos == string::npos ? "" : s.substr(pos));
    if (op == "FILE") {
      if (!sendTo("/tmp/file_req", packet))
        line(1, "INFO\tFile service unavailable");
    } else if (!sendTo("/tmp/chat_srv_in", packet))
      disconnectClient();
  }
  return nullptr;
}
void *receiver(void *) {
  Reader incoming, done;
  while (running()) {
    if (ready(receiveFd, 20))
      incoming.readSome(receiveFd, [](string s) {
        if (s == "DISCONNECTED") {
          disconnectClient();
          return;
        }
        if (s == "PONG")
          return;
        if (s.rfind("CHAT\t", 0) == 0 || s.rfind("DM\t", 0) == 0 ||
            s.rfind("NOTICE\t", 0) == 0) {
          Guard lock(historyMutex);
          historyBuffer.push_back(s);
          if (historyBuffer.size() > 500)
            historyBuffer.pop_front();
          if (!line(logger.in, s))
            line(1, "INFO\tHistory write failed");
        }
        line(1, s);
      });
    // Only one receiver drains the shared notification FIFO at a time.
    if (doneFd >= 0 && ready(doneFd, 0) && !flock(doneFd, LOCK_EX | LOCK_NB)) {
      while (ready(doneFd, 0) && done.readSome(doneFd, [](string s) {
        sendTo("/tmp/chat_srv_in", s);
      })) {
      }
      flock(doneFd, LOCK_UN);
    }
  }
  return nullptr;
}
int main(int argc, char **argv) {
  setup();
  if (argc != 3 || !valid(argv[1]) || !valid(argv[2]))
    return 1;
  name = argv[1];
  output = "/tmp/chat_out_" + name;
  try {
    receiveFd = fifo(output);
  } catch (exception &e) {
    line(1, string("ERROR\t") + e.what());
    return 1;
  }
  doneFd = open("/tmp/file_done", O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
  logger = spawnChild({"./chat_logger", name});
  close(logger.out);
  signal(SIGALRM, [](int) {
    tick = 1;
    alarm(5);
  });
  alarm(5);
  outgoing.put("JOIN\t" + string(argv[2]));
  auto a = startThread(sender), b = startThread(receiver, 128 * 1024);
  Reader commands;
  while (running()) {
    if (ready(0, 50) &&
        !commands.readSome(0, [](string s) { outgoing.put(s); }))
      break;
    // Check the server FIFO even after an abnormal exit without a disconnect
    // notice.
    int f = open("/tmp/chat_srv_in",
                 O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (f < 0 && errno != EINTR) {
      disconnectClient();
      break;
    }
    if (f >= 0)
      close(f);
  }
  stopping = true;
  alarm(0);
  pthread_join(a, nullptr);
  pthread_join(b, nullptr);
  sendTo("/tmp/chat_srv_in", "LEAVE\t" + name);
  close(logger.in);
  reap(logger.pid);
  close(receiveFd);
  close(doneFd);
  unlink(output.c_str());
}
