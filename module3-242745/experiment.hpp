#pragma once
#include <bits/stdc++.h>
struct Transfer {
  double seconds;
  int priority;
};
double transferWait(std::vector<Transfer> jobs, bool shortest) {
  std::stable_sort(jobs.begin(), jobs.end(), [=](auto a, auto b) {
    return shortest ? a.seconds < b.seconds : a.priority > b.priority;
  });
  double freeAt[2] = {0, 0}, total = 0;
  for (auto j : jobs) {
    auto &slot = freeAt[freeAt[1] < freeAt[0]];
    total += slot;
    slot += j.seconds;
  }
  return total / jobs.size();
}
