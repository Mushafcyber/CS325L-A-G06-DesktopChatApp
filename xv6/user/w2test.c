#include "kernel/types.h"
#include "user/user.h"

int main(void) {
  int status=-1,t=-1,pid=fork();
  if(pid==0){pause(5); exit(42);}
  int ok=pid>0 && wait2(&status,&t)==pid && status==42 && t>=5;
  printf("w2test %s status=%d elapsed=%d\n",ok?"PASS":"FAIL",status,t);
  exit(!ok);
}
