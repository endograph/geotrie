// Apply an inclusive chord threshold in the shared row index's local units.
// On a numerically ambiguous boundary, use the complete exact tree instead.
template<int R>
bool bounded(const rows::Index& index,const uint8_t* rec,u32 header,
             float64x2_t st,double radius2,u32* out,size_t& count) {
    const uint8_t* addr[R];
    index.expand<R>(rec,header,addr);
    float32x4_t d[R];
    index.distances<R>([&](u32 j){return addr[j];},header,st,d);
    double norm=1+st[0]*st[0]+st[1]*st[1], width=index.scale[header&31].width;
    double limit=radius2*norm/(4*width*width);
    // Deliberately looser than the separation certificate for ranking.
    double pad=limit*0.00004+1.e-6*std::sqrt(limit)+1.e-12;
    rows::V key[R],best[3];
    constexpr u32 mask=(1u<<rows::slotBits<R>)-1;
    rows::V lane={0,1,2,3};
#pragma clang loop unroll(full)
    for(int i=0;i<R;i++) key[i]=(vreinterpretq_u32_f32(d[i])&~mask)|(lane+u32(4*i));
    rows::smallest<R>(key,best);
    u32 slots[12];
    float values[12];
    for(int i=0;i<3;i++) {
        vst1q_u32(slots+4*i,best[i]&mask);
        vst1q_f32(values+4*i,vreinterpretq_f32_u32(best[i]&~mask));
    }
    count=0;
    for(int i=0;i<10;i++) {
        if(values[i]>limit+pad) break;
        if(values[i]>=limit-pad || !rows::Index::apart(values[i],values[i+1],rows::errRel<R>))
            return false;
        u32 slot=slots[i];
        memcpy(out+i,addr[slot/4]+24+4*(slot%4),4);
        ++count;
    }
    return true;
}
bool bounded(const rows::Index& index,const Query& q,u32* out,size_t& count) {
    auto w=rows::locate(q.center);
    u32 e=index.find(w),h;
    if(e>>30==rows::EXACT) return false;
    uint8_t tmp[8];
    auto* r=index.record(e,tmp);
    memcpy(&h,r,4);
    switch((h>>5)&3) {
        case 0:return bounded<8>(index,r,h,w.st,q.radius2,out,count);
        case 1:return bounded<12>(index,r,h,w.st,q.radius2,out,count);
        case 2:return bounded<16>(index,r,h,w.st,q.radius2,out,count);
        default:return bounded<24>(index,r,h,w.st,q.radius2,out,count);
    }
}
