// One work item per target. Preserve every 16-port frame and the empty root.
#include <cuda_runtime.h>
#include <cstdio>
#include <vector>
#include <cstring>
__global__ void project(const unsigned *degree, unsigned n, unsigned *counts) {
    unsigned i=blockIdx.x*blockDim.x+threadIdx.x;
    if(i>=n) return;
    unsigned k=degree[i];
    if(!k) atomicAdd(counts,1u);
    if(k/16) atomicAdd(counts+16,k/16);
    if(k%16) atomicAdd(counts+k%16,1u);
}
#define CUDA(call) if((call)!=cudaSuccess) return 2
// Reverse every target and block to its stable occurrence, then dereference it.
// The sorted directory is the actual (target,block) array used by Atlas.pick.
__global__ void inverse(const unsigned *degree, unsigned n, const uint2 *keys,
                        const unsigned *offset, unsigned *bad) {
    unsigned t=blockIdx.x*blockDim.x+threadIdx.x;
    if(t>=n) return;
    unsigned count=degree[t];
    for(unsigned block=0; block==0 || block*16<count; ++block) {
        unsigned k=min(16u,count-block*16);
        unsigned lo=offset[k], hi=offset[k+1];
        while(lo<hi) {
            unsigned mid=lo+(hi-lo)/2;
            if(keys[mid].x<t+1) lo=mid+1;
            else hi=mid;
        }
        unsigned pos=lo+(k==16 ? block : 0);
        if(pos>=offset[k+1] || keys[pos].x!=t+1 || keys[pos].y!=block)
            atomicAdd(bad,1u);
    }
}

int main(int argc,char **argv){
    unsigned n;
    if(fread(&n,4,1,stdin)!=1||!n||n>100000000) return 1;
    std::vector<unsigned> degrees(n);
    if(fread(degrees.data(),4,n,stdin)!=n) return 1;
    unsigned *d,*b,counts[17];
    CUDA(cudaMalloc(&d,4ull*n));
    CUDA(cudaMalloc(&b,sizeof counts));
    CUDA(cudaMemset(b,0,sizeof counts));
    CUDA(cudaMemcpy(d,degrees.data(),4ull*n,cudaMemcpyHostToDevice));
    project<<<(n+255)/256,256>>>(d,n,b);
    CUDA(cudaMemcpy(counts,b,sizeof counts,cudaMemcpyDeviceToHost));
    if(argc==2 && !std::strcmp(argv[1],"--inverse")) {
        unsigned offsets[18]={}, errors=0;
        for(unsigned i=0;i<17;++i) offsets[i+1]=offsets[i]+counts[i];
        std::vector<uint2> keys(offsets[17]);
        if(fread(keys.data(),sizeof(uint2),keys.size(),stdin)!=keys.size() || getchar()!=EOF) return 1;
        uint2 *directory;
        unsigned *starts;
        CUDA(cudaMalloc(&directory,keys.size()*sizeof(uint2)));
        CUDA(cudaMalloc(&starts,sizeof offsets));
        CUDA(cudaMemcpy(directory,keys.data(),keys.size()*sizeof(uint2),cudaMemcpyHostToDevice));
        CUDA(cudaMemcpy(starts,offsets,sizeof offsets,cudaMemcpyHostToDevice));
        CUDA(cudaMemset(b,0,sizeof errors));
        inverse<<<(n+255)/256,256>>>(d,n,directory,starts,b);
        CUDA(cudaMemcpy(&errors,b,sizeof errors,cudaMemcpyDeviceToHost));
        printf("{\"targets\":%u,\"blocks\":%u,\"errors\":%u}\n",n,offsets[17],errors);
        return errors!=0;
    }
    return fwrite(counts,sizeof counts,1,stdout)!=1;
}
