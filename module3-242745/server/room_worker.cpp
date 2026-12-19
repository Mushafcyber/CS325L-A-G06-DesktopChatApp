#include "../common.hpp"
int main(int argc, char **argv) {
  if (argc != 2)
    return 1;
  string s;
  while (getline(cin, s)) {
    auto v = split(s);
    if (v.size() == 2)
      cout << "CHAT\t" << argv[1] << "\t" << v[0] << "\t" << v[1] << endl;
  }
}
