#pragma once
#include <bits/stdc++.h>
// All requests arrive at time zero. Waiting excludes time spent in service.
double delivery(std::vector<int> burst, bool rr) {
  std::deque<int> ready;
  for (int i = 0; i < (int)burst.size(); i++)
    ready.push_back(i);
  auto left = burst;
  double clock = 0, total = 0;
  while (!ready.empty()) {
    int i = ready.front();
    ready.pop_front();
    int work = rr ? std::min(3, left[i]) : left[i];
    clock += work;
    left[i] -= work;
    if (left[i])
      ready.push_back(i);
    else
      total += clock - burst[i];
  }
  return total / burst.size();
}
