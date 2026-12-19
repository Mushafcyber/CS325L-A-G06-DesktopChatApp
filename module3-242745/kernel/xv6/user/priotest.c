#include "kernel/types.h"
#include "user/user.h"

int main(void) {
  int me=getpid(), f[2], status;
  if(pipe(f)<0 || setpriority(me,9)<0) exit(1);
  int low=fork();
  if(low==0){write(f[1],"L",1); exit(0);}
  int high=fork();
  if(high==0){write(f[1],"H",1); exit(0);}
  if(low<0 || high<0) exit(1);
  setpriority(low,1);
  setpriority(high,8);
  char a=0,b=0;
  read(f[0],&a,1);
  read(f[0],&b,1);
  wait(&status); wait(&status);
  int ok=a=='H' && b=='L' && setpriority(me,10)==-1;
  printf("priotest %s order=%c%c (use CPUS=1)\n",ok?"PASS":"FAIL",a,b);
  exit(!ok);
}
