#pragma once
#include <bits/stdc++.h>
// Fixed partitions; each request occupies its entire selected block.
double waste(std::vector<int> blocks, const std::vector<int> &requests,
             bool best) {
  double used = 0, slack = 0;
  for (int bytes : requests) {
    int pick = -1;
    for (int i = 0; i < (int)blocks.size(); ++i) {
      if (blocks[i] >= bytes && (pick < 0 || blocks[i] < blocks[pick])) {
        pick = i;
        if (!best)
          break;
      }
    }
    if (pick < 0)
      throw std::runtime_error("pool exhausted");
    used += blocks[pick];
    slack += blocks[pick] - bytes;
    blocks[pick] = 0;
  }
  return 100 * slack / used;
}
