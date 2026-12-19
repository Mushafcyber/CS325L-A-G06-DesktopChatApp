#include "../common.hpp"
string source, partial;
bool success = false;
void *copyChunks(void *) {
  int in = open(source.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  struct stat st;
  if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode))
    return nullptr;
  int out = open(partial.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (out < 0)
    return nullptr;
  char buf[65536];
  long long bytes = 0;
  Reader control;
  bool hold = false;
  while (running()) {
    if (ready(0, hold ? 30 : 0) &&
        !control.readSome(0, [&](string s) { hold = s == "HOLD"; }))
      break;
    if (hold)
      continue;
    ssize_t n = read(in, buf, sizeof buf);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0)
      break;
    if (!n) {
      success = bytes == st.st_size && !fsync(out);
      break;
    }
    if (write(out, buf, n) != n)
      break;
    bytes += n;
    if (!line(1, to_string(bytes)))
      break;
    usleep(35000); // Keep a 5 MiB demo long enough to pause.
  }
  if (close(out))
    success = false;
  close(in);
  return nullptr;
}
int main(int argc, char **argv) {
  setup();
  if (argc != 3)
    return 1;
  source = argv[1];
  partial = argv[2];
  pthread_join(startThread(copyChunks, 256 * 1024), nullptr);
  return success && running() ? 0 : 1;
}
