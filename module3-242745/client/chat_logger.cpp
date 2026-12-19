#include "../common.hpp"
int main(int argc, char **argv) {
  if (argc != 2 || !valid(argv[1]))
    return 1;
  fs::create_directories("data/history");
  ofstream out("data/history/" + string(argv[1]) + ".txt", ios::app);
  string s;
  while (getline(cin, s)) {
    out << s << endl;
    if (!out)
      return 1;
  }
}
