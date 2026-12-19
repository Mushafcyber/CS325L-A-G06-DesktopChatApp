#include "../common.hpp"
int main(int argc, char **argv) {
  if (argc != 2 || !valid(argv[1]))
    return 1;
  fs::create_directories("data/history");
  ofstream out("data/history/" + string(argv[1]) + ".txt", ios::app);
  string s;
  while (getline(cin, s)) {
    auto now = time(nullptr);
    out << put_time(localtime(&now), "%Y-%m-%d %H:%M:%S") << "\t" << s << endl;
    if (!out)
      return 1;
  }
}
