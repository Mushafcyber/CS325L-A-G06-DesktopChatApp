#include "kernel/types.h"
#include "user/user.h"

int main(void) {
  int a=getsyscount();
  getpid(); getpid();
  int b=getsyscount();
  int ok=b-a==3;
  printf("sctest %s delta=%d\n",ok?"PASS":"FAIL",b-a);
  exit(!ok);
}
