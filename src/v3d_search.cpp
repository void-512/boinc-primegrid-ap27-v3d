#include <vulkan/vulkan.h>
#include "ap27_v3d/small_primes.hpp"
#include "ap27_v3d/tile_layout.hpp"
#include "ap27_v3d/v3d_search.h"
#include "embedded_shaders.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

static constexpr uint64_t MOD=258559632607830ULL;
static constexpr uint64_t PRIM23=223092870ULL;
static constexpr uint32_t SEEDS=32, PER_SEED=12673;
static constexpr auto LAST_EARLY_PRIME=small_primes[ap27_v3d::FIRST_STAGE_PRIME_COUNT-1];
static constexpr uint32_t FIRST_MASK_COUNT=LAST_EARLY_PRIME.offset+LAST_EARLY_PRIME.p;
static_assert(MOD < ap27_v3d::SECOND_SHIFT_RECORD_TAG);
static constexpr uint64_t PRES5=126273308948010ULL;
static constexpr uint64_t PRES6=115526644356690ULL, PRES7=48784836341100ULL;
static constexpr uint64_t PRES8=100794433050510ULL;

void check(VkResult r,const char* what) { if(r!=VK_SUCCESS)throw std::runtime_error(std::string(what)+": VkResult "+std::to_string(r)); }
uint64_t pack(uint32_t lo,uint32_t hi) { return uint64_t(lo)|(uint64_t(hi)<<32); }
struct U2 { uint32_t lo,hi; };
U2 split(uint64_t x) { return {uint32_t(x),uint32_t(x>>32)}; }
struct U4 { uint32_t x,y,z,w; };
struct SeedData { U2 seeds[32]; U2 offsets[71]; uint32_t deltas[32]; };
uint64_t residue(uint64_t pres,uint32_t K) { return (pres*(K%17835)+((pres*17835)%MOD)*(K/17835))%MOD; }
uint32_t modinv(uint32_t a,uint32_t p) {
    uint32_t r=1,e=p-2; a%=p;
    while(e){if(e&1)r=(r*a)%p; a=(a*a)%p; e>>=1;}
    return r;
}
uint32_t wrapped_delta(uint32_t d,uint32_t p,uint32_t mod_r) { return d<mod_r ? d+(p-mod_r) : d-mod_r; }
SeedData make_seed_offsets(uint32_t K){
    SeedData d{};
    const uint64_t s43=residue(PRES5,K),s47=residue(PRES6,K),s53=residue(PRES7,K),s59=residue(PRES8,K);
    for(uint32_t i=0;i<19;i++)d.offsets[i]=split((i*s43)%MOD);
    for(uint32_t i=0;i<23;i++)d.offsets[19+i]=split((i*s47)%MOD);
    for(uint32_t i=0;i<29;i++)d.offsets[42+i]=split((i*s53)%MOD);
    uint32_t idx=0,rk=0;
    constexpr uint32_t n_early=ap27_v3d::FIRST_STAGE_PRIME_COUNT;
    while(idx<n_early){
        uint32_t rem=n_early-idx;
        int width=10; uint32_t cnt=std::min(3u,rem);
        if(small_primes[std::min(idx+3,n_early-1)].p<=127 && rem>=4){width=8; cnt=4;}
        else if(small_primes[n_early-1].p<=127 && rem<=4){width=8; cnt=rem;}
        uint32_t dv=0,wv=0;
        for(uint32_t lane=0;lane<cnt;lane++){
            uint32_t pi=idx+lane, p=small_primes[pi].p, dp, wp;
            if(pi<ap27_v3d::ALU_PRIME_COUNT){
                dp=(uint32_t(s59%p)*modinv(uint32_t(MOD%p),p))%p;
                wp=wrapped_delta(dp,p,1u);
            } else {
                dp=uint32_t(s59%p);
                wp=wrapped_delta(dp,p,uint32_t(MOD%p));
            }
            dv|=(dp<<(lane*width)); wv|=(wp<<(lane*width));
        }
        d.deltas[2*rk]=dv; d.deltas[2*rk+1]=wv;
        rk++; idx+=cnt;
    }
    return d;
}
void fill_seed_tile(SeedData& d,const uint64_t* n43,uint32_t base,uint32_t count){
    for(uint32_t i=0;i<count;i++)d.seeds[i]=split(n43[base+i]);
}
// When K is divisible by small sieve primes, step = K*23# == 0 (mod p), so those
// primes eliminate only 1 residue instead of 24 and survivor counts increase.
// Size tiles per K so every sieve and candidate buffer stays within capacity.
uint32_t choose_tile_seeds(uint32_t K){
    constexpr double words_per_seed=2.0*double(PER_SEED)*35.0;
    constexpr double headroom=0.85;
    double p_bit=1.0;
    uint32_t max_seeds=SEEDS;
    auto clamp_words=[&](uint32_t capacity){
        double p_word=1.0-std::pow(1.0-p_bit,64.0);
        double expected=words_per_seed*p_word;
        if(expected>0.0){
            uint32_t lim=static_cast<uint32_t>(std::floor((double(capacity)*headroom)/expected));
            max_seeds=std::min(max_seeds,std::max(1u,lim));
        }
    };
    for(size_t i=0;i<small_primes.size();++i){
        uint32_t p=small_primes[i].p;
        p_bit*=(K%p==0u) ? (double(p-1u)/double(p)) : (double(p-24u)/double(p));
        uint32_t n=static_cast<uint32_t>(i+1);
        if(n==ap27_v3d::FIRST_STAGE_PRIME_COUNT) clamp_words(ap27_v3d::EARLY_RECORD_CAPACITY);
        else if(n==ap27_v3d::MID_A_STAGE_PRIME_COUNT) clamp_words(ap27_v3d::MID_A_RECORD_CAPACITY);
        else if(n==ap27_v3d::MID_B_STAGE_PRIME_COUNT) clamp_words(ap27_v3d::INTERMEDIATE_RECORD_CAPACITY);
    }
    double expected_cands=words_per_seed*64.0*p_bit;
    if(expected_cands>0.0){
        uint32_t lim=static_cast<uint32_t>(std::floor((double(ap27_v3d::CANDIDATE_CAPACITY)*headroom)/expected_cands));
        max_seeds=std::min(max_seeds,std::max(1u,lim));
    }
    return max_seeds;
}
void fill_masks(std::span<U2,mask_count> masks,uint64_t step,uint32_t shift){
    std::array<uint8_t,small_primes.back().p> ok{};
    for(const auto& prime:small_primes){
        uint32_t p=prime.p; std::fill_n(ok.begin(),p,uint8_t{1});
        for(uint32_t j=p-23;j<=p;j++) ok[(j*(step%p))%p]=0;
        uint32_t modp=MOD%p;
        for(uint32_t i=0;i<p;i++){
            uint64_t bits=0;
            uint32_t r=(i+shift*modp)%p;
            for(uint32_t b=0;b<64;b++){
                if(ok[r])bits|=1ULL<<b;
                r+=modp;
                if(r>=p)r-=p;
            }
            masks[prime.offset+i]=split(bits);
        }
    }
}
uint32_t memory_type(VkPhysicalDevice gpu,uint32_t bits,VkMemoryPropertyFlags flags){
    VkPhysicalDeviceMemoryProperties p;vkGetPhysicalDeviceMemoryProperties(gpu,&p);
    for(uint32_t i=0;i<p.memoryTypeCount;i++)if((bits&(1u<<i))&&(p.memoryTypes[i].propertyFlags&flags)==flags)return i;
    throw std::runtime_error("no host coherent V3D memory");
}
struct Buffer{VkBuffer b{};VkDeviceMemory m{};void* ptr{};VkDeviceSize size{};};
Buffer make_buffer(VkDevice dev,VkPhysicalDevice gpu,VkDeviceSize size,VkBufferUsageFlags usage){
    Buffer out;out.size=size;
    try {
        VkBufferCreateInfo c{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};c.size=size;c.usage=usage|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        check(vkCreateBuffer(dev,&c,nullptr,&out.b),"buffer create");
        VkMemoryRequirements req;vkGetBufferMemoryRequirements(dev,out.b,&req);
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};a.allocationSize=req.size;
        a.memoryTypeIndex=memory_type(gpu,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkAllocateMemory(dev,&a,nullptr,&out.m),"buffer memory");
        check(vkBindBufferMemory(dev,out.b,out.m,0),"buffer bind");
        check(vkMapMemory(dev,out.m,0,size,0,&out.ptr),"buffer map");
        return out;
    } catch (...) {
        if(out.ptr)vkUnmapMemory(dev,out.m);
        if(out.b)vkDestroyBuffer(dev,out.b,nullptr);
        if(out.m)vkFreeMemory(dev,out.m,nullptr);
        throw;
    }
}
void destroy(VkDevice dev,Buffer& b){vkUnmapMemory(dev,b.m);vkDestroyBuffer(dev,b.b,nullptr);vkFreeMemory(dev,b.m,nullptr);}

struct V3D {
    V3D(const V3D&)=delete;
    V3D& operator=(const V3D&)=delete;
    VkInstance instance{}; VkDevice dev{}; VkQueue queue{}; VkPhysicalDevice gpu{};
    VkDescriptorSetLayout dsl{}; VkPipelineLayout layout{}; VkDescriptorPool pool{};
    VkDescriptorSet set{}; VkCommandPool command_pool{}; VkCommandBuffer cb{}; VkFence fence{};
    std::array<Buffer,7> b{}; std::array<VkShaderModule,13> modules{};
    std::array<VkPipeline,13> pipelines{};
    // One in-flight tile: seeds/control change in mapped buffers; commands only
    // depend on K, shift and seed count (including the final partial tile).
    std::array<uint32_t,3> recorded_key{};
    std::array<U2,mask_count> base_masks{};
    uint64_t mask_step=0;
    V3D(){
      try {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion=VK_API_VERSION_1_2; app.pApplicationName="AP27 BOINC V3D";
        VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ic.pApplicationInfo=&app;
        check(vkCreateInstance(&ic,nullptr,&instance),"instance");
        uint32_t ng=0; check(vkEnumeratePhysicalDevices(instance,&ng,nullptr),"enumerate");
        std::vector<VkPhysicalDevice> gpus(ng); check(vkEnumeratePhysicalDevices(instance,&ng,gpus.data()),"devices");
        for(auto g:gpus){VkPhysicalDeviceProperties p;vkGetPhysicalDeviceProperties(g,&p);
            if(p.vendorID==0x14e4 && std::strstr(p.deviceName,"V3D")){gpu=g;break;}}
        if(!gpu)throw std::runtime_error("V3D unavailable");
        uint32_t nq=0;vkGetPhysicalDeviceQueueFamilyProperties(gpu,&nq,nullptr);
        std::vector<VkQueueFamilyProperties> qp(nq);vkGetPhysicalDeviceQueueFamilyProperties(gpu,&nq,qp.data());
        uint32_t family=nq;for(uint32_t i=0;i<nq;i++)if(qp[i].queueFlags&VK_QUEUE_COMPUTE_BIT){family=i;break;}
        if(family==nq)throw std::runtime_error("V3D compute queue unavailable");
        float priority=1;VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qc.queueFamilyIndex=family;qc.queueCount=1;qc.pQueuePriorities=&priority;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dc.queueCreateInfoCount=1;dc.pQueueCreateInfos=&qc;
        check(vkCreateDevice(gpu,&dc,nullptr,&dev),"device");vkGetDeviceQueue(dev,family,0,&queue);
        constexpr std::array<VkDeviceSize,7> sizes={sizeof(SeedData),
            sizeof(U2)*(2*mask_count),sizeof(U4)*ap27_v3d::EARLY_RECORD_CAPACITY,
            sizeof(U2)*ap27_v3d::CANDIDATE_CAPACITY,
            sizeof(U4)*ap27_v3d::MID_A_RECORD_CAPACITY,128,sizeof(U4)*FIRST_MASK_COUNT};
        for(size_t i=0;i<b.size();++i)
            b[i]=make_buffer(dev,gpu,sizes[i],i==5?VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT:0);
        VkDescriptorSetLayoutBinding lb[7]{};for(uint32_t i=0;i<b.size();i++){lb[i].binding=i;lb[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;lb[i].descriptorCount=1;lb[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;}
        VkDescriptorSetLayoutCreateInfo lc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};lc.bindingCount=b.size();lc.pBindings=lb;
        check(vkCreateDescriptorSetLayout(dev,&lc,nullptr,&dsl),"descriptor layout");
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(ap27_v3d::PushConstants)};
        VkPipelineLayoutCreateInfo pc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pc.setLayoutCount=1;pc.pSetLayouts=&dsl;pc.pushConstantRangeCount=1;pc.pPushConstantRanges=&range;
        check(vkCreatePipelineLayout(dev,&pc,nullptr,&layout),"pipeline layout");
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,7};VkDescriptorPoolCreateInfo dpc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};dpc.maxSets=1;dpc.poolSizeCount=1;dpc.pPoolSizes=&ps;
        check(vkCreateDescriptorPool(dev,&dpc,nullptr,&pool),"descriptor pool");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};da.descriptorPool=pool;da.descriptorSetCount=1;da.pSetLayouts=&dsl;
        check(vkAllocateDescriptorSets(dev,&da,&set),"descriptor set");
        VkDescriptorBufferInfo info[7]{};VkWriteDescriptorSet writes[7]{};
        for(uint32_t i=0;i<b.size();i++){info[i]={b[i].b,0,VK_WHOLE_SIZE};writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[i].dstSet=set;writes[i].dstBinding=i;writes[i].descriptorCount=1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].pBufferInfo=&info[i];}
        vkUpdateDescriptorSets(dev,b.size(),writes,0,nullptr);
        for(size_t i=0;i<modules.size();i++){
            const auto words=ap27_v3d::shaders::stages[i];
            VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};sm.codeSize=words.size_bytes();sm.pCode=words.data();
            check(vkCreateShaderModule(dev,&sm,nullptr,&modules[i]),"shader module");
            VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};cp.layout=layout;
            cp.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};cp.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;cp.stage.module=modules[i];cp.stage.pName="main";
            check(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&cp,nullptr,&pipelines[i]),"compute pipeline");
        }
        VkCommandPoolCreateInfo cpc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};cpc.queueFamilyIndex=family;cpc.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(dev,&cpc,nullptr,&command_pool),"command pool");
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=command_pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;
        check(vkAllocateCommandBuffers(dev,&ca,&cb),"command buffer");
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};check(vkCreateFence(dev,&fc,nullptr,&fence),"fence");
      } catch (...) { destroy_all(); throw; }
    }
    ~V3D(){ destroy_all(); }
    void destroy_all() noexcept {
        if(dev)vkDeviceWaitIdle(dev);
        if(fence)vkDestroyFence(dev,fence,nullptr);if(command_pool)vkDestroyCommandPool(dev,command_pool,nullptr);
        for(size_t i=0;i<modules.size();i++){if(pipelines[i])vkDestroyPipeline(dev,pipelines[i],nullptr);if(modules[i])vkDestroyShaderModule(dev,modules[i],nullptr);}
        if(pool)vkDestroyDescriptorPool(dev,pool,nullptr);if(layout)vkDestroyPipelineLayout(dev,layout,nullptr);if(dsl)vkDestroyDescriptorSetLayout(dev,dsl,nullptr);
        for(auto& x:b)if(x.b)destroy(dev,x);
        if(dev)vkDestroyDevice(dev,nullptr);if(instance)vkDestroyInstance(instance,nullptr);
    }
    void prepare_pair(uint64_t step,uint32_t shift){
        auto* masks=static_cast<U2*>(b[1].ptr);
        // For a fixed K, shift only rotates each prime's mask table.
        if(mask_step!=step) {
            fill_masks(base_masks,step,0);
            mask_step=step;
        }
        // Store both rotated shifts consecutively so middle/late stages avoid wrap branches.
        for(uint32_t s=0;s<2;s++){
            uint32_t sh=shift+s*64u;
            U2* dst=masks+s*mask_count;
            for(const auto& prime:small_primes) {
                uint32_t rotation=(uint64_t(sh)*(MOD%prime.p))%prime.p;
                const U2* base=base_masks.data()+prime.offset;
                std::copy_n(base+rotation,prime.p-rotation,dst+prime.offset);
                std::copy_n(base,rotation,dst+prime.offset+prime.p-rotation);
            }
        }
        // The first stage fetches both shifts in one aligned 16-byte lookup.
        auto* pairs=static_cast<U4*>(b[6].ptr);
        for(uint32_t pi=0;pi<ap27_v3d::FIRST_STAGE_PRIME_COUNT;pi++){
            auto prime=small_primes[pi];
            for(uint32_t i=0;i<prime.p;i++){
                auto a=masks[prime.offset+i];
                auto other=masks[mask_count+prime.offset+i];
                pairs[prime.offset+i]={a.lo,a.hi,other.lo,other.hi};
            }
        }
    }
    void record_pair(uint32_t K,uint32_t count,uint32_t shift){
        uint64_t step=uint64_t(K)*PRIM23;
        uint64_t s59=residue(PRES8,K);uint32_t n59=count*PER_SEED;
        ap27_v3d::PushConstants push{uint32_t(s59),uint32_t(s59>>32),uint32_t(step),uint32_t(step>>32),
                                     shift,n59,ap27_v3d::CANDIDATE_CAPACITY,
                                     ap27_v3d::EARLY_RECORD_CAPACITY,{}};
        // Build bias-shifted periodic bitmask words for the zero-TMU ALU primes (61..89).
        uint32_t poff=0;
        std::array<uint8_t,128> ok{};
        for(uint32_t pi=0;pi<ap27_v3d::ALU_PRIME_COUNT;pi++){
            uint32_t p=small_primes[pi].p;
            std::fill_n(ok.begin(),p,uint8_t{1});
            for(uint32_t j=p-23;j<=p;j++) ok[(j*(step%p))%p]=0;
            uint32_t modp=uint32_t(MOD%p);
            uint32_t nw=(p==61) ? 6u : 7u;
            uint32_t shift_bits=(p==61) ? 3u : (96u-p);
            for(uint32_t k=shift_bits;k<nw*32u;k++){
                uint32_t r=(uint64_t(shift+(k-shift_bits))*modp)%p;
                if(ok[r]) push.alu_masks[poff+(k>>5)] |= (1u<<(k&31u));
            }
            poff+=nw;
        }
        check(vkResetCommandBuffer(cb,0),"reset command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};check(vkBeginCommandBuffer(cb,&begin),"begin command buffer");
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdPushConstants(cb,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
        // 4-stage sieve (early, MidA, MidB, late) followed by 3-stage divergence-free PRP.
        for(uint32_t stage=0;stage<13;stage++){
            vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines[stage]);
            if(stage==0)vkCmdDispatch(cb,(n59+ap27_v3d::BULK_WORKGROUP_SIZE-1)/ap27_v3d::BULK_WORKGROUP_SIZE,1,1);
            else if(stage&1u)vkCmdDispatch(cb,1,1,1);
            else vkCmdDispatchIndirect(cb,b[5].b,
                (stage<=6?ap27_v3d::SIEVE_DISPATCH_WORD:ap27_v3d::CHECK_DISPATCH_WORD)*sizeof(uint32_t));
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask=stage==12?VK_ACCESS_HOST_READ_BIT:(VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
            VkPipelineStageFlags dst=stage==12?VK_PIPELINE_STAGE_HOST_BIT:(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT);
            vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,dst,0,1,&barrier,0,nullptr,0,nullptr);
        }
        check(vkEndCommandBuffer(cb),"end command buffer");
    }
    enum class TileResult { Ok, Overflow };
    TileResult tile_pair(uint32_t K,const SeedData& seeds,uint32_t count,uint32_t shift,std::vector<APHit>& hits){
        std::memcpy(b[0].ptr,&seeds,sizeof(seeds));
        std::memset(b[5].ptr,0,b[5].size);
        const std::array<uint32_t,3> key{K,count,shift};
        if(recorded_key!=key) {
            record_pair(K,count,shift);
            recorded_key=key;
        }
        check(vkResetFences(dev,1,&fence),"reset fence");
        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};sub.commandBufferCount=1;sub.pCommandBuffers=&cb;
        check(vkQueueSubmit(queue,1,&sub,fence),"queue submit");
        check(vkWaitForFences(dev,1,&fence,VK_TRUE,300000000000ULL),"wait tile fence");
        const uint32_t* control=static_cast<const uint32_t*>(b[5].ptr);
        const uint32_t err=control[ap27_v3d::ERROR_FLAGS_WORD];
        const uint32_t early_cnt=control[ap27_v3d::EARLY_RECORD_COUNT_WORD];
        const uint32_t mid_a_cnt=control[ap27_v3d::MID_A_RECORD_COUNT_WORD];
        const uint32_t mid_b_cnt=control[ap27_v3d::INTERMEDIATE_RECORD_COUNT_WORD];
        const uint32_t cand_cnt=control[ap27_v3d::CANDIDATE_COUNT_WORD];
        const uint32_t final_cnt=control[ap27_v3d::FINAL_RECORD_COUNT_WORD];
        const uint32_t hit_count=control[ap27_v3d::AP_HIT_COUNT_WORD];
        if((err & 4u) || final_cnt > mid_b_cnt) {
            char msg[256];
            std::snprintf(msg,sizeof(msg),
                "V3D invalid PRP arithmetic or record count (err=0x%x early=%u mid_a=%u mid_b=%u final=%u cand=%u hits=%u count=%u shift=%u)",
                err,early_cnt,mid_a_cnt,mid_b_cnt,final_cnt,cand_cnt,hit_count,count,shift);
            throw std::runtime_error(msg);
        }
        const bool overflow=(err & (1u | 2u | 8u))!=0u ||
            early_cnt > ap27_v3d::EARLY_RECORD_CAPACITY ||
            mid_a_cnt > ap27_v3d::MID_A_RECORD_CAPACITY ||
            mid_b_cnt > ap27_v3d::INTERMEDIATE_RECORD_CAPACITY ||
            cand_cnt > ap27_v3d::CANDIDATE_CAPACITY;
        if(overflow) {
            if(count > 1u) return TileResult::Overflow;
            char msg[256];
            std::snprintf(msg,sizeof(msg),
                "V3D output overflow at count=1 (err=0x%x early=%u/%u mid_a=%u/%u mid_b=%u/%u cand=%u/%u hits=%u shift=%u)",
                err,early_cnt,ap27_v3d::EARLY_RECORD_CAPACITY,
                mid_a_cnt,ap27_v3d::MID_A_RECORD_CAPACITY,
                mid_b_cnt,ap27_v3d::INTERMEDIATE_RECORD_CAPACITY,
                cand_cnt,ap27_v3d::CANDIDATE_CAPACITY,hit_count,shift);
            throw std::runtime_error(msg);
        }
        if(err) {
            char msg[160];
            std::snprintf(msg,sizeof(msg),"V3D unexpected error flags 0x%x (count=%u shift=%u)",err,count,shift);
            throw std::runtime_error(msg);
        }
        // The PRP stage appends only AP10+ hits. Full per-candidate statuses
        // remain available for the oracle, but production never scans them.
        if(hit_count > cand_cnt)
            throw std::runtime_error("V3D hit count overflow");
        // Middle sieve has retired the early-record tail before PRP writes hits.
        const U4* results=static_cast<const U4*>(b[2].ptr)+ap27_v3d::HIT_RECORD_OFFSET;
        for(uint32_t i=0;i<hit_count;i++) {
            if(!(results[i].w&2u) || results[i].x<10u)
                throw std::runtime_error("V3D invalid hit record");
            hits.push_back({results[i].x,pack(results[i].y,results[i].z)});
        }
        return TileResult::Ok;
    }
};

static std::unique_ptr<V3D> active_v3d;
void v3d_search_init(){
    active_v3d=std::make_unique<V3D>();
    std::fprintf(stderr,"AP27 backend: V3D Vulkan\n");
}
void v3d_search_cleanup(){active_v3d.reset();}
std::vector<APHit> search_ap27_k(unsigned K,unsigned start_shift,const uint64_t* n43,
                                const std::function<void(double)>& tile_done){
    if(!active_v3d)throw std::runtime_error("V3D not initialized");
    std::vector<APHit> hits;hits.reserve(256);
    uint64_t step=uint64_t(K)*PRIM23;
    SeedData seeds=make_seed_offsets(K);
    uint32_t tile_seeds=choose_tile_seeds(K);
    constexpr uint32_t total_seed_pairs=5u*10840u;
    uint32_t completed_seeds=0;
    auto run_range=[&](auto& self,uint32_t base,uint32_t count,uint32_t shift)->void {
        fill_seed_tile(seeds,n43,base,count);
        if(active_v3d->tile_pair(K,seeds,count,shift,hits)==V3D::TileResult::Ok) {
            completed_seeds+=count;
            tile_done(double(completed_seeds)/double(total_seed_pairs));
            return;
        }
        uint32_t left=count/2u;
        uint32_t right=count-left;
        tile_seeds=std::min(tile_seeds,left);
        self(self,base,left,shift);
        self(self,base+left,right,shift);
    };
    // Restarts replay an interrupted K, so pairing does not change checkpoints.
    for(uint32_t shift=start_shift;shift<start_shift+640;shift+=128){
        active_v3d->prepare_pair(step,shift);
        for(uint32_t base=0;base<10840;){
            uint32_t count=std::min(tile_seeds,10840u-base);
            run_range(run_range,base,count,shift);
            base+=count;
        }
        std::fprintf(stderr,"K=%u shifts=%u,%u AP10+ hits=%zu\n",K,shift,shift+64,hits.size());
    }
    std::sort(hits.begin(),hits.end(),[](const APHit& a,const APHit& b){
        return a.first<b.first || (a.first==b.first && a.length<b.length);
    });
    return hits;
}
