// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef WOPLAY_MODULE
#include <vulkan/vulkan.h>
#include "TicoShaderChain.h"
#include "native_game.h"
#include <array>
#include <cstring>
#include <strings.h>
#include <cstdlib>
#include <stdexcept>

// Decode LUTs with the same image loader as overlays.
extern "C" unsigned char* stbi_load(const char* file, int* w, int* h, int* components, int desired) {
    if (components) *components = 4;
    return desired == 4 ? wo_load_overlay_rgba(file, w, h) : nullptr;
}
extern "C" void stbi_image_free(void* pixels) { std::free(pixels); }

namespace TicoVulkan {
// The game owns the device, queue and resettable command pool. Allocate one
// upload command buffer for the two chains and reuse it after the queue drains.
static Context s_ctx;
static VkCommandPool s_commandPool;
static VkCommandBuffer s_upload;
static unsigned slot;
static std::array<std::vector<std::function<void()>>, kFramesInFlight> deferred;
const Context& Ctx() { return s_ctx; }
uint32_t FrameIndex() { return slot; }
void DeferDestroy(std::function<void()> fn) { deferred[slot].push_back(std::move(fn)); }
void Collect(unsigned index) {
    for (auto& fn : deferred[index]) fn();
    deferred[index].clear();
}
void WaitIdle() { vkQueueWaitIdle(s_ctx.queue); }
// DraStic binds the output view in its own descriptor set.
ImTextureID RegisterImage(VkImageView view) { return reinterpret_cast<ImTextureID>(view); }
void UnregisterImage(ImTextureID) {}
static bool Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) woplay_core_log(4, "Slang", operation);
    return result == VK_SUCCESS;
}

// Allocation and transition helpers adapted from woplay-snes9x/tico/TicoVulkan.cpp.
bool FindMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props, uint32_t &index)
{
    for (uint32_t i = 0; i < s_ctx.memProps.memoryTypeCount; i++)
    {
        if ((typeBits & (1u << i)) &&
            (s_ctx.memProps.memoryTypes[i].propertyFlags & props) == props)
        {
            index = i;
            return true;
        }
    }
    return false;
}

VkCommandBuffer BeginOneShot()
{
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!s_upload || !Check(vkBeginCommandBuffer(s_upload, &bi), "vkBeginCommandBuffer"))
        throw std::runtime_error("Cannot begin Slang upload");
    return s_upload;
}

void EndOneShot(VkCommandBuffer cmd)
{
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    if (!Check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer") ||
        !Check(vkQueueSubmit(s_ctx.queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit") ||
        !Check(vkQueueWaitIdle(s_ctx.queue), "vkQueueWaitIdle"))
        throw std::runtime_error("Cannot submit Slang upload");
}

void TransitionImage(VkCommandBuffer cmd, VkImage image, uint32_t mipLevels,
                     VkImageLayout oldLayout, VkImageLayout newLayout,
                     VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                     VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = oldLayout;
    b.newLayout = newLayout;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool CreateImage(Image &out, uint32_t width, uint32_t height, VkFormat format,
                 VkImageUsageFlags usage, uint32_t mipLevels, bool swizzleAlphaOne)
{
    out = {};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {width, height, 1};
    ci.mipLevels = mipLevels;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (width > 4096 || height > 4096 || !Check(vkCreateImage(s_ctx.device, &ci, nullptr, &out.image), "vkCreateImage"))
        return false;

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(s_ctx.device, out.image, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    if (!FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, ai.memoryTypeIndex) ||
        !Check(vkAllocateMemory(s_ctx.device, &ai, nullptr, &out.memory), "vkAllocateMemory(image)"))
    {
        DestroyImage(out);
        return false;
    }
    if (vkBindImageMemory(s_ctx.device, out.image, out.memory, 0) != VK_SUCCESS) {
        DestroyImage(out);
        return false;
    }

    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = out.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    if (swizzleAlphaOne)
        vci.components.a = VK_COMPONENT_SWIZZLE_ONE;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
    if (!Check(vkCreateImageView(s_ctx.device, &vci, nullptr, &out.view), "vkCreateImageView"))
    {
        DestroyImage(out);
        return false;
    }

    out.format = format;
    out.width = width;
    out.height = height;
    out.mipLevels = mipLevels;
    out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

void DestroyImage(Image &img)
{
    if (img.view)
        vkDestroyImageView(s_ctx.device, img.view, nullptr);
    if (img.image)
        vkDestroyImage(s_ctx.device, img.image, nullptr);
    if (img.memory)
        vkFreeMemory(s_ctx.device, img.memory, nullptr);
    img = {};
}

void DeferDestroyImage(Image &img)
{
    if (!img.image)
        return;
    Image copy = img;
    img = {};
    DeferDestroy([copy]() mutable { DestroyImage(copy); });
}

bool CreateBuffer(Buffer &out, VkDeviceSize size, VkBufferUsageFlags usage)
{
    out = {};
    VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!Check(vkCreateBuffer(s_ctx.device, &ci, nullptr, &out.buffer), "vkCreateBuffer"))
        return false;

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(s_ctx.device, out.buffer, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    if (!FindMemoryType(req.memoryTypeBits,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        ai.memoryTypeIndex) ||
        !Check(vkAllocateMemory(s_ctx.device, &ai, nullptr, &out.memory), "vkAllocateMemory(buffer)"))
    {
        DestroyBuffer(out);
        return false;
    }
    if (vkBindBufferMemory(s_ctx.device, out.buffer, out.memory, 0) != VK_SUCCESS ||
        vkMapMemory(s_ctx.device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped) != VK_SUCCESS) {
        DestroyBuffer(out);
        return false;
    }
    out.size = size;
    return true;
}

void DestroyBuffer(Buffer &buf)
{
    if (buf.mapped) vkUnmapMemory(s_ctx.device, buf.memory);
    if (buf.buffer)
        vkDestroyBuffer(s_ctx.device, buf.buffer, nullptr);
    if (buf.memory)
        vkFreeMemory(s_ctx.device, buf.memory, nullptr);
    buf = {};
}

void DeferDestroyBuffer(Buffer &buf)
{
    if (!buf.buffer)
        return;
    Buffer copy = buf;
    buf = {};
    DeferDestroy([copy]() mutable { DestroyBuffer(copy); });
}

} // namespace TicoVulkan

namespace WoEffects {
using namespace TicoVulkan;
static std::array<std::unique_ptr<TicoShaderChain>, 2> chains;

static bool initialized=false;
static std::string current;

extern "C" void ds_slang_setup(VkPhysicalDevice gpu,VkDevice device,VkQueue queue,unsigned family,VkCommandPool pool){
    if(!gpu || !device || !queue || !pool)return;
    s_commandPool=pool;
    slot=0;
    s_ctx.gpu=gpu;
    s_ctx.device=device;
    s_ctx.queue=queue;
    s_ctx.queueFamily=family;
    vkGetPhysicalDeviceProperties(gpu,&s_ctx.props);
    vkGetPhysicalDeviceMemoryProperties(gpu,&s_ctx.memProps);
    initialized=true;
}
static void release(){
    for(auto& chain:chains)chain.reset();
    for(unsigned i=0;i<kFramesInFlight;++i)Collect(i);
    current.clear();
}
extern "C" void ds_slang_shutdown(){
    if(!initialized)return;
    release();
    if(s_upload)vkFreeCommandBuffers(s_ctx.device,s_commandPool,1,&s_upload);
    s_upload=VK_NULL_HANDLE;
    s_commandPool=VK_NULL_HANDLE;
    TicoSlang::Shutdown();
    s_ctx={};
    initialized=false;
}
extern "C" bool ds_slang_load(const char* path,char* message,size_t length){
    const auto fail=[&](const char* reason){
        woplay_core_log(4,"Slang",reason);
        if(message && length)snprintf(message,length,"%s",reason);
        return false;
    };
    if(!initialized || !path || !*path)return fail("Slang renderer or shader path unavailable");
    if(current==path)return true;
    if(!Check(vkQueueWaitIdle(s_ctx.queue),"vkQueueWaitIdle"))return fail("Slang queue unavailable");
    if(!s_upload){
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=s_commandPool;
        ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount=1;
        if(!Check(vkAllocateCommandBuffers(s_ctx.device,&ai,&s_upload),"vkAllocateCommandBuffers")){
            s_upload=VK_NULL_HANDLE;
            return fail("Cannot allocate Slang upload commands");
        }
    }
    release();
    try {
        std::string error;
        for(auto& chain:chains){
            chain=std::make_unique<TicoShaderChain>();
            if(!chain->Init() || !chain->LoadPreset(path,error)){
                release();
                return fail(error.empty()?"Cannot initialize Slang":error.c_str());
            }
        }
        current=path;
    } catch(const std::exception& e) {
        release();
        return fail(e.what());
    }
    woplay_core_log(2,"Slang","Loaded Vulkan filters for both NDS screens");
    return true;
}
extern "C" VkImageView ds_slang_process(VkCommandBuffer cmd,unsigned frame,unsigned screen,VkImage image,
                                        unsigned sw,unsigned sh,unsigned width,unsigned height){
    if(!initialized||!cmd||!image||!sw||!sh||!width||!height||screen>=2||!chains[screen]||frame>=kFramesInFlight)return VK_NULL_HANDLE;
    slot=frame;
    if(screen==0)Collect(slot);
    auto& chain=chains[screen];
    chain->SetSourceImage(image,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,sw,sh);
    const auto id=chain->Process(cmd,width,height,float(sw)/sh,60.0);
    return id==ImTextureID_Invalid ? VK_NULL_HANDLE : reinterpret_cast<VkImageView>(id);
}
}
#endif
