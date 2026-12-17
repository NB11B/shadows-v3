#include <cuda_runtime.h>
#include <sqlite3.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CK(x) do{if((x)!=cudaSuccess){fprintf(stderr,"CUDA failure %d\n",__LINE__);exit(2);}}while(0)
// The archive includes signed histories of up to 316 D/T/B events.
// 320 symbols over four primitives need at most 640 bits plus a carry.
#ifdef SHADOWS_LONG
constexpr int limbs=21, maxword=320;
#else
constexpr int limbs=8, maxword=118;
#endif
struct Big{
 unsigned v[limbs];
 __host__ __device__ void mul(unsigned m,unsigned add=0){
  unsigned long long t=add;
  for(int i=0;i<limbs;i++){t+=(unsigned long long)v[i]*m;v[i]=t;t>>=32;}
 }
 __device__ void divi(unsigned m){
  unsigned long long t=0;
  for(int i=limbs-1;i>=0;i--){t=(t<<32)+v[i];v[i]=t/m;t%=m;}
 }
 __device__ bool take(Big b){
  Big a=*this;unsigned long long borrow=0;
  for(int i=0;i<limbs;i++){unsigned long long x=(unsigned long long)a.v[i]-b.v[i]-borrow;a.v[i]=x;borrow=x>>63;}
  if(borrow)return false;
  *this=a;return true;
 }
};
struct Row{char w[maxword+2];int c[4];Big rank;};
__global__ void check(Row *rows,int n,int *bad){
 int i=blockIdx.x*blockDim.x+threadIdx.x;if(i>=n)return;
 Row a=rows[i];Big size={{1}};int len=0;
 for(int j=0;j<4;j++)for(int k=1;k<=a.c[j];k++){size.mul(++len);size.divi(k);}
 bool ok=len<=maxword && a.w[len]==0;
 for(int p=0;ok && p<len;p++){
  int j=0;
  for(;j<4;j++)if(a.c[j]){
   Big part=size;part.mul(a.c[j]);part.divi(len-p);
   if(!a.rank.take(part)){size=part;a.c[j]--;break;}
  }
  ok=j<4 && a.w[p]=="DTBR"[j];
 }
 if(!ok)atomicAdd(bad,1);
}
int main(int argc,char**argv){
 if(argc!=3 || atoi(argv[2])<1)return 1;
 sqlite3* db;if(sqlite3_open_v2(argv[1],&db,SQLITE_OPEN_READONLY,NULL))return 2;
 sqlite3_stmt *s;
 if(sqlite3_prepare_v2(db,argc==3?"select * from gpu_input":"select w,d,t,b,r,rank0 from word union all select w,d,t,b,r,rank_decimal from lane_run",-1,&s,0))return 3;
 const int N=65536;Row *a,*g;int *b;CK(cudaMallocHost(&a,N*sizeof(Row)));CK(cudaMalloc(&g,N*sizeof(Row)));CK(cudaMalloc(&b,4));CK(cudaMemset(b,0,4));
 int rc,total=0,errors;do{
 int n=0;
 while(n<N && (rc=sqlite3_step(s))==SQLITE_ROW){
 Row &x=a[n++];x={};if(sqlite3_column_bytes(s,0)>maxword)return 4;
 strcpy(x.w,(const char*)sqlite3_column_text(s,0));
 for(int j=0;j<4;j++)x.c[j]=sqlite3_column_int(s,j+1);
 for(auto p=sqlite3_column_text(s,5);*p;p++)x.rank.mul(10,*p-'0');
 }
 if(n){CK(cudaMemcpy(g,a,n*sizeof(Row),cudaMemcpyHostToDevice));check<<<(n+127)/128,128>>>(g,n,b);CK(cudaGetLastError());total+=n;}
 }while(rc==SQLITE_ROW);
 CK(cudaMemcpy(&errors,b,4,cudaMemcpyDeviceToHost));
 cudaDeviceProp d;CK(cudaGetDeviceProperties(&d,0));
 printf("{\"device\":\"%s\",\"rows\":%d,\"errors\":%d}\n",d.name,total,errors);
 return errors||total!=atoi(argv[2])||rc!=SQLITE_DONE;
}
