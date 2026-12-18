#pragma once
/* 各编译单元独立持有哈希状态，联网和存储任务互不覆盖。 */
static const uint32_t k[64]={
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,
    0x923f82a4U,0xab1c5ed5U,0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,
    0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,0xe49b69c1U,0xefbe4786U,
    0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,
    0x06ca6351U,0x14292967U,0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,
    0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,0xa2bfe8a1U,0xa81a664bU,
    0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,
    0x5b9cca4fU,0x682e6ff3U,0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,
    0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U};
static uint32_t h[8], w[64], used, bytes;
static uint8_t block[64];
static uint32_t rot(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void init(void){
    const uint32_t iv[8]={
    0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,0x510e527fU,0x9b05688cU,
    0x1f83d9abU,0x5be0cd19U};
    memcpy(h,iv,sizeof h);
    used=bytes=0;
}
static void compress(void){
    for(unsigned i=0;i<16;i++){
        uint8_t *b=block+4*i;
        w[i]=(uint32_t)b[0]<<24|(uint32_t)b[1]<<16|(uint32_t)b[2]<<8|b[3];
    }
    for(unsigned i=16;i<64;i++){
        uint32_t x=w[i-15],y=w[i-2];
        w[i]=w[i-16]+(rot(x,7)^rot(x,18)^(x>>3))+w[i-7]+(rot(y,17)^rot(y,19)^(y>>10));
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],z=h[7];
    for(unsigned i=0;i<64;i++){
        uint32_t t=z+(rot(e,6)^rot(e,11)^rot(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        uint32_t u=(rot(a,2)^rot(a,13)^rot(a,22))+((a&b)^(b&c)^(a&c));
        z=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
}
static void update(const uint8_t *s,unsigned n){
    bytes+=n;
    while(n--){
        block[used++]=*s++;
        if(used==64){compress();used=0;}
    }
}
static void finish(uint8_t *out){
    uint32_t bits=bytes*8;
    uint8_t pad[72]={0x80};
    unsigned n=used<56?64-used:128-used;
    for(unsigned i=0;i<4;i++)pad[n-1-i]=bits>>(8*i);
    update(pad,n);
    for(unsigned i=0;i<32;i++)out[i]=h[i/4]>>(24-(i%4)*8);
}
