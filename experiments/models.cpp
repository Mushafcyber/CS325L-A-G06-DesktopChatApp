#include "../module2-242832/experiment.hpp"
#include "../module3-242745/experiment.hpp"
#include "../module1-242730/experiment.hpp"
#include <bits/stdc++.h>
using namespace std;
int main() {
  mt19937 rng(325);
  assert(delivery({5, 1}, false) == 2.5 && delivery({5, 1}, true) == 2);
  assert(waste({100, 50}, {50}, true) == 0 &&
         waste({100, 50}, {50}, false) == 50);
  assert(transferWait({{6, 3}, {4, 2}, {3, 1}}, true) == 1);
  for (int i = 1; i <= 20; i++) {
    double a = 0, b = 0, c = 0, d = 0, e = 0, f = 0;
    for (int rep = 0; rep < 25; rep++) {
      vector<int> burst, blocks, requests;
      vector<Transfer> jobs;
      for (int k = 0; k < 10 * i; k++)
        burst.push_back(1 + rng() % 12);
      a += delivery(burst, false);
      b += delivery(burst, true);
      if (i <= 10) {
        for (int k = 0; k < 50 * i; k++) {
          requests.push_back(16 + rng() % 497);
          blocks.push_back(32 + rng() % 481);
          blocks.push_back(512);
        }
        shuffle(blocks.begin(), blocks.end(), rng);
        c += waste(blocks, requests, false);
        d += waste(blocks, requests, true);
        for (int k = 0; k < 5 * i; k++)
          jobs.push_back({(1 + rng() % 100) / 10.0, int(rng() % 5)});
        e += transferWait(jobs, true);
        f += transferWait(jobs, false);
      }
    }
    cout << "server," << i * 10 << "," << a / 25 << "," << b / 25 << "\n";
    if (i <= 10)
      cout << "client," << i * 50 << "," << c / 25 << "," << d / 25
           << "\nfiles," << i * 5 << "," << e / 25 << "," << f / 25 << "\n";
  }
}
