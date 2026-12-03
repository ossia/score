#include <Gfx/Graph/rt/RtDescriptors.hpp>
#include <Gfx/Graph/rt/RtError.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <ossia/detail/small_vector.hpp>

#include <algorithm>

namespace score::gfx
{
namespace
{
using rtdetail::setError;

// Layouts of a few tens of bindings stay on the stack.
using LayoutBindings = ossia::small_vector<VkDescriptorSetLayoutBinding, 32>;

bool sameLayout(
    std::span<const VkDescriptorSetLayoutBinding> a,
    std::span<const VkDescriptorSetLayoutBinding> b) noexcept
{
  if(a.size() != b.size())
    return false;
  for(std::size_t i = 0; i < a.size(); i++)
    if(a[i].binding != b[i].binding || a[i].descriptorType != b[i].descriptorType
       || a[i].descriptorCount != b[i].descriptorCount || a[i].stageFlags != b[i].stageFlags)
      return false;
  return true;
}

// rtLayoutBindings, into @p out. False with @p error set for a list that
// describes no layout.
bool layoutOf(std::span<const RtBinding> bindings, LayoutBindings& out, std::string* error)
{
  out.clear();
  struct Key
  {
    uint32_t binding;
    uint32_t element;
    RtBindingKind kind;
  };
  ossia::small_vector<Key, 64> keys;
  keys.reserve(bindings.size());
  for(const auto& b : bindings)
    keys.push_back(Key{b.binding, b.arrayElement, b.kind});
  std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) {
    return a.binding != b.binding ? a.binding < b.binding : a.element < b.element;
  });

  // The elements of a binding are next to each other, in order.
  for(std::size_t i = 1; i < keys.size(); i++)
  {
    if(keys[i].binding != keys[i - 1].binding)
      continue;
    if(keys[i].kind != keys[i - 1].kind)
    {
      setError(
          error,
          "binding " + std::to_string(keys[i].binding) + " is given two kinds of resource");
      return false;
    }
    if(keys[i].element == keys[i - 1].element)
    {
      setError(
          error, "binding " + std::to_string(keys[i].binding) + ", element "
                     + std::to_string(keys[i].element) + " is given twice");
      return false;
    }
  }

  for(std::size_t first = 0; first < keys.size();)
  {
    std::size_t end = first + 1;
    while(end < keys.size() && keys[end].binding == keys[first].binding)
      end++;
    // No element twice: they are 0 .. count - 1 when the last one is count - 1.
    const std::size_t count = end - first;
    if(std::size_t(keys[end - 1].element) + 1 != count)
    {
      setError(
          error, "binding " + std::to_string(keys[first].binding)
                     + " is an array with a missing element");
      out.clear();
      return false;
    }
    VkDescriptorSetLayoutBinding l{};
    l.binding = keys[first].binding;
    l.descriptorType = rtDescriptorType(keys[first].kind);
    l.descriptorCount = uint32_t(count);
    l.stageFlags = rtLayoutStages;
    out.push_back(l);
    first = end;
  }
  return true;
}

// What a binding lacks to be written, null when it has its handles.
const char* missingHandle(const RtBinding& b) noexcept
{
  switch(b.kind)
  {
    case RtBindingKind::AccelerationStructure:
      return b.accelerationStructure == VK_NULL_HANDLE ? "acceleration structure" : nullptr;
    case RtBindingKind::StorageImage:
    case RtBindingKind::SampledImage:
      return b.view == VK_NULL_HANDLE ? "image view" : nullptr;
    case RtBindingKind::CombinedImageSampler:
      if(b.view == VK_NULL_HANDLE)
        return "image view";
      return b.sampler == VK_NULL_HANDLE ? "sampler" : nullptr;
    case RtBindingKind::Sampler:
      return b.sampler == VK_NULL_HANDLE ? "sampler" : nullptr;
    case RtBindingKind::UniformBuffer:
    case RtBindingKind::StorageBuffer:
      return b.buffer == VK_NULL_HANDLE ? "buffer" : nullptr;
  }
  return nullptr;
}

// Whether the binding says which objects its handles are.
bool identified(const RtBinding& b) noexcept
{
  switch(b.kind)
  {
    case RtBindingKind::CombinedImageSampler:
      return b.identity != 0 && b.samplerIdentity != 0;
    case RtBindingKind::Sampler:
      return b.samplerIdentity != 0;
    default:
      return b.identity != 0;
  }
}
}

bool rtBindingNeedsWrite(const RtBinding& last, const RtBinding& next) noexcept
{
  return !identified(next) || last.binding != next.binding || last.kind != next.kind
         || last.arrayElement != next.arrayElement
         || last.accelerationStructure != next.accelerationStructure
         || last.view != next.view || last.layout != next.layout
         || last.sampler != next.sampler || last.buffer != next.buffer
         || last.offset != next.offset || last.range != next.range
         || last.identity != next.identity || last.samplerIdentity != next.samplerIdentity;
}

VkDescriptorType rtDescriptorType(RtBindingKind kind) noexcept
{
  switch(kind)
  {
    case RtBindingKind::AccelerationStructure:
      return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    case RtBindingKind::StorageImage:
      return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case RtBindingKind::UniformBuffer:
      return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case RtBindingKind::StorageBuffer:
      return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case RtBindingKind::CombinedImageSampler:
      return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case RtBindingKind::SampledImage:
      return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case RtBindingKind::Sampler:
      return VK_DESCRIPTOR_TYPE_SAMPLER;
  }
  return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
}

std::vector<VkDescriptorSetLayoutBinding>
rtLayoutBindings(std::span<const RtBinding> bindings, std::string* error)
{
  LayoutBindings layout;
  if(!layoutOf(bindings, layout, error))
    return {};
  return std::vector<VkDescriptorSetLayoutBinding>(layout.begin(), layout.end());
}

std::vector<VkDescriptorPoolSize>
rtPoolSizes(std::span<const VkDescriptorSetLayoutBinding> layout, uint32_t sets)
{
  std::vector<VkDescriptorPoolSize> out;
  for(const auto& l : layout)
  {
    auto it = std::find_if(out.begin(), out.end(), [&](const VkDescriptorPoolSize& s) {
      return s.type == l.descriptorType;
    });
    if(it == out.end())
      out.push_back(VkDescriptorPoolSize{l.descriptorType, l.descriptorCount * sets});
    else
      it->descriptorCount += l.descriptorCount * sets;
  }
  return out;
}

RtDescriptorSets RtDescriptorSets::create(
    const RtDevice& d, std::span<const RtBinding> bindings, int frameSlots,
    std::string* error)
{
  RtDescriptorSets s;
  if(!d)
  {
    setError(error, "no ray tracing device");
    return s;
  }
  if(frameSlots < 1 || frameSlots > MaxSlots)
  {
    setError(error, "unsupported number of frame slots");
    return s;
  }
  s.layoutBindings = rtLayoutBindings(bindings, error);
  if(s.layoutBindings.empty())
  {
    if(bindings.empty())
      setError(error, "a descriptor set needs at least one binding");
    return {};
  }

  VkDescriptorSetLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layoutInfo.bindingCount = uint32_t(s.layoutBindings.size());
  layoutInfo.pBindings = s.layoutBindings.data();
  if(d.vk.CreateDescriptorSetLayout(d.dev, &layoutInfo, nullptr, &s.layout) != VK_SUCCESS)
  {
    setError(error, "vkCreateDescriptorSetLayout failed");
    return {};
  }

  const auto sizes = rtPoolSizes(s.layoutBindings, uint32_t(frameSlots));
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = uint32_t(frameSlots);
  poolInfo.poolSizeCount = uint32_t(sizes.size());
  poolInfo.pPoolSizes = sizes.data();
  if(d.vk.CreateDescriptorPool(d.dev, &poolInfo, nullptr, &s.pool) != VK_SUCCESS)
  {
    s.pool = VK_NULL_HANDLE;
    s.destroy(d);
    setError(error, "vkCreateDescriptorPool failed");
    return {};
  }

  std::array<VkDescriptorSetLayout, MaxSlots> layouts;
  layouts.fill(s.layout);
  VkDescriptorSetAllocateInfo alloc{};
  alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  alloc.descriptorPool = s.pool;
  alloc.descriptorSetCount = uint32_t(frameSlots);
  alloc.pSetLayouts = layouts.data();
  if(d.vk.AllocateDescriptorSets(d.dev, &alloc, s.sets.data()) != VK_SUCCESS)
  {
    s.destroy(d);
    setError(error, "vkAllocateDescriptorSets failed");
    return {};
  }
  s.slots = frameSlots;
  return s;
}

bool RtDescriptorSets::compatible(std::span<const RtBinding> bindings) const
{
  LayoutBindings other;
  return layoutOf(bindings, other, nullptr) && !other.empty()
         && sameLayout(other, layoutBindings);
}

bool RtDescriptorSets::write(
    const RtDevice& d, int slot, std::span<const RtBinding> bindings, std::string* error)
{
  if(!d || layout == VK_NULL_HANDLE || slot < 0 || slot >= slots)
  {
    setError(error, "no descriptor set for this frame slot");
    return false;
  }

  // The layout a list describes depends on its binding numbers, kinds and
  // array elements only: a list that has the ones of the list checked last
  // has its layout.
  const std::size_t n = bindings.size();
  bool checked = checkedShape.size() == n;
  for(std::size_t i = 0; checked && i < n; i++)
    checked = checkedShape[i]
              == Shape{bindings[i].binding, bindings[i].arrayElement, bindings[i].kind};
  if(!checked)
  {
    if(!compatible(bindings))
    {
      setError(
          error, "the bindings do not have the layout the descriptor sets were made with");
      return false;
    }
    checkedShape.resize(n);
    for(std::size_t i = 0; i < n; i++)
      checkedShape[i] = Shape{bindings[i].binding, bindings[i].arrayElement, bindings[i].kind};
  }

  for(const auto& b : bindings)
    if(const char* what = missingHandle(b))
    {
      setError(error, std::string{"binding "} + std::to_string(b.binding) + " has no " + what);
      return false;
    }

  // The structs the writes point at must not move: sized up front.
  auto& s = scratch;
  s.writes.clear();
  if(s.writes.capacity() < n)
    s.writes.reserve(n);
  if(s.images.size() < n)
  {
    s.images.resize(n);
    s.buffers.resize(n);
    s.structures.resize(n);
    s.handles.resize(n);
  }

  std::vector<RtBinding>& last = written[slot];
  for(std::size_t i = 0; i < n; i++)
  {
    const auto& b = bindings[i];
    if(i < last.size() && !rtBindingNeedsWrite(last[i], b))
      continue;

    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = sets[slot];
    w.dstBinding = b.binding;
    w.dstArrayElement = b.arrayElement;
    w.descriptorCount = 1;
    w.descriptorType = rtDescriptorType(b.kind);
    switch(b.kind)
    {
      case RtBindingKind::AccelerationStructure:
        s.handles[i] = b.accelerationStructure;
        s.structures[i] = {};
        s.structures[i].sType
            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        s.structures[i].accelerationStructureCount = 1;
        s.structures[i].pAccelerationStructures = &s.handles[i];
        w.pNext = &s.structures[i];
        break;
      case RtBindingKind::StorageImage:
      case RtBindingKind::SampledImage:
        s.images[i] = {};
        s.images[i].imageView = b.view;
        s.images[i].imageLayout = b.layout;
        w.pImageInfo = &s.images[i];
        break;
      case RtBindingKind::CombinedImageSampler:
        s.images[i] = {};
        s.images[i].imageView = b.view;
        s.images[i].imageLayout = b.layout;
        s.images[i].sampler = b.sampler;
        w.pImageInfo = &s.images[i];
        break;
      case RtBindingKind::Sampler:
        s.images[i] = {};
        s.images[i].sampler = b.sampler;
        w.pImageInfo = &s.images[i];
        break;
      case RtBindingKind::UniformBuffer:
      case RtBindingKind::StorageBuffer:
        s.buffers[i] = {};
        s.buffers[i].buffer = b.buffer;
        s.buffers[i].offset = b.offset;
        s.buffers[i].range = b.range;
        w.pBufferInfo = &s.buffers[i];
        break;
    }
    s.writes.push_back(w);
  }

  if(!s.writes.empty())
    d.vk.UpdateDescriptorSets(d.dev, uint32_t(s.writes.size()), s.writes.data(), 0, nullptr);
  descriptorsWritten += s.writes.size();
  descriptorsKept += n - s.writes.size();
  last.assign(bindings.begin(), bindings.end());
  lastUsedSlot = slot;
  return true;
}

bool RtDescriptorSets::destroy(const RtDevice& d)
{
  if(pool != VK_NULL_HANDLE || layout != VK_NULL_HANDLE)
  {
    if(d.dev == VK_NULL_HANDLE || !d.vk.DestroyDescriptorPool
       || !d.vk.DestroyDescriptorSetLayout)
      return false;
    // The sets go with their pool.
    if(pool != VK_NULL_HANDLE)
      d.vk.DestroyDescriptorPool(d.dev, pool, nullptr);
    if(layout != VK_NULL_HANDLE)
      d.vk.DestroyDescriptorSetLayout(d.dev, layout, nullptr);
  }
  *this = {};
  return true;
}

std::vector<RtQRhiBinding> rtDescribeBindings(
    std::span<const QRhiShaderResourceBinding> bindings, std::string* error)
{
  std::vector<RtQRhiBinding> out;
  rtDescribeBindings(bindings, out, error);
  return out;
}

bool rtDescribeBindings(
    std::span<const QRhiShaderResourceBinding> bindings, std::vector<RtQRhiBinding>& out,
    std::string* error)
{
  using B = QRhiShaderResourceBinding;
  out.clear();
  out.reserve(bindings.size());
  for(const auto& binding : bindings)
  {
    // The layout of QRhiShaderResourceBinding is its Data (qrhi.h: `Data d`
    // is the only member); read as Gfx/Graph/Utils.cpp does.
    const auto& d = *reinterpret_cast<const B::Data*>(&binding);
    const auto fail = [&](const char* what) {
      setError(error, "binding " + std::to_string(d.binding) + ": " + what);
      out.clear();
      return false;
    };
    if(d.binding < 0)
      return fail("negative binding number");

    RtQRhiBinding b;
    b.binding = uint32_t(d.binding);
    switch(d.type)
    {
      case B::UniformBuffer:
        if(!d.u.ubuf.buf)
          return fail("no buffer");
        if(d.u.ubuf.hasDynamicOffset)
          return fail("uniform buffers with a dynamic offset are not supported");
        b.kind = RtBindingKind::UniformBuffer;
        b.buffer = d.u.ubuf.buf;
        b.offset = d.u.ubuf.offset;
        b.size = d.u.ubuf.maybeSize;
        out.push_back(b);
        break;

      case B::SampledTexture:
        if(d.u.stex.count < 1 || d.u.stex.count > B::Data::MAX_TEX_SAMPLER_ARRAY_SIZE)
          return fail("no texture");
        for(int i = 0; i < d.u.stex.count; i++)
        {
          if(!d.u.stex.texSamplers[i].tex || !d.u.stex.texSamplers[i].sampler)
            return fail("no texture or no sampler");
          b.kind = RtBindingKind::CombinedImageSampler;
          b.arrayElement = uint32_t(i);
          b.texture = d.u.stex.texSamplers[i].tex;
          b.sampler = d.u.stex.texSamplers[i].sampler;
          out.push_back(b);
        }
        break;

      case B::ImageLoad:
      case B::ImageStore:
      case B::ImageLoadStore:
        if(!d.u.simage.tex)
          return fail("no texture");
        b.kind = RtBindingKind::StorageImage;
        b.texture = d.u.simage.tex;
        b.level = d.u.simage.level;
        b.written = d.type != B::ImageLoad;
        out.push_back(b);
        break;

      case B::BufferLoad:
      case B::BufferStore:
      case B::BufferLoadStore:
        if(!d.u.sbuf.buf)
          return fail("no buffer");
        b.kind = RtBindingKind::StorageBuffer;
        b.buffer = d.u.sbuf.buf;
        b.offset = d.u.sbuf.offset;
        b.size = d.u.sbuf.maybeSize;
        b.written = d.type != B::BufferLoad;
        out.push_back(b);
        break;

      case B::Texture:
        if(d.u.stex.count < 1 || d.u.stex.count > B::Data::MAX_TEX_SAMPLER_ARRAY_SIZE)
          return fail("no texture");
        for(int i = 0; i < d.u.stex.count; i++)
        {
          if(!d.u.stex.texSamplers[i].tex)
            return fail("no texture");
          b.kind = RtBindingKind::SampledImage;
          b.arrayElement = uint32_t(i);
          b.texture = d.u.stex.texSamplers[i].tex;
          out.push_back(b);
        }
        break;

      case B::Sampler:
        if(!d.u.stex.texSamplers[0].sampler)
          return fail("no sampler");
        b.kind = RtBindingKind::Sampler;
        b.sampler = d.u.stex.texSamplers[0].sampler;
        out.push_back(b);
        break;
    }
  }
  return true;
}

bool rtUseBindings(
    const RtDevice& d, const RtFrameCommands& cmd, std::span<const RtQRhiBinding> bindings,
    std::vector<RtBinding>& out, std::string* error, VkPipelineStageFlags stage)
{
  RtTextureUse sampledUse = rtSampledTextureUse;
  sampledUse.stage = stage;
  if(!d || !cmd)
  {
    setError(error, "no ray tracing device or no command buffer");
    return false;
  }
  const auto fail = [&](const RtQRhiBinding& b, const char* what) {
    setError(error, "binding " + std::to_string(b.binding) + ": " + what);
    return false;
  };

  // The textures bound as storage images. An image is in one layout at a
  // time: one that is also sampled in this set is sampled in the layout of
  // the storage image (GENERAL, which sampling allows), and is put in that
  // state once, with what every binding of it does to it.
  struct Stored
  {
    QRhiTexture* texture{};
    bool written{};
    bool used{};
  };
  ossia::small_vector<Stored, 8> stored;
  const auto storedTexture = [&](const QRhiTexture* texture) -> Stored* {
    for(Stored& s : stored)
      if(s.texture == texture)
        return &s;
    return nullptr;
  };
  for(const auto& b : bindings)
  {
    if(b.kind != RtBindingKind::StorageImage || !b.texture)
      continue;
    if(Stored* s = storedTexture(b.texture))
      s->written = s->written || b.written;
    else
      stored.push_back({b.texture, b.written, false});
  }
  const auto useStored = [&](Stored& s) {
    if(s.used)
      return;
    s.used = true;
    RtTextureUse use = rtStorageImageUse;
    use.stage = stage;
    if(!s.written)
      use.access = VK_ACCESS_SHADER_READ_BIT;
    rtUseTexture(d, cmd, *s.texture, use);
  };

  for(const auto& b : bindings)
  {
    RtBinding n;
    n.binding = b.binding;
    n.kind = b.kind;
    n.arrayElement = b.arrayElement;
    switch(b.kind)
    {
      case RtBindingKind::UniformBuffer:
      case RtBindingKind::StorageBuffer:
      {
        if(!b.buffer)
          return fail(b, "no buffer");
        VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT;
        if(b.written)
          access |= VK_ACCESS_SHADER_WRITE_BIT;
        n.buffer = rtUseBuffer(d, cmd, *b.buffer, access, stage);
        if(n.buffer == VK_NULL_HANDLE)
          return fail(b, "the buffer has not been created");
        n.offset = b.offset;
        n.range = b.size ? VkDeviceSize(b.size) : VK_WHOLE_SIZE;
        n.identity = rtBufferIdentity(*b.buffer);
        break;
      }
      case RtBindingKind::StorageImage:
      {
        if(!b.texture)
          return fail(b, "no texture");
        // The view QRhi made covers every level, and a storage image
        // descriptor addresses the first level of its view.
        if(b.level != 0)
          return fail(b, "storage images of a mip level other than 0 are not supported");
        n.view = rtNativeImageView(*b.texture);
        if(n.view == VK_NULL_HANDLE)
          return fail(b, "the texture has not been created");
        useStored(*storedTexture(b.texture));
        n.layout = rtStorageImageUse.layout;
        n.identity = rtTextureIdentity(*b.texture);
        break;
      }
      case RtBindingKind::CombinedImageSampler:
      {
        if(!b.texture || !b.sampler)
          return fail(b, "no texture or no sampler");
        n.view = rtNativeImageView(*b.texture);
        n.sampler = rtNativeSampler(*b.sampler);
        if(n.view == VK_NULL_HANDLE || n.sampler == VK_NULL_HANDLE)
          return fail(b, "the texture or the sampler has not been created");
        if(Stored* s = storedTexture(b.texture))
        {
          useStored(*s);
          n.layout = rtStorageImageUse.layout;
        }
        else
        {
          rtUseTexture(d, cmd, *b.texture, sampledUse);
          n.layout = rtSampledTextureUse.layout;
        }
        rtUseSampler(cmd, *b.sampler);
        n.identity = rtTextureIdentity(*b.texture);
        n.samplerIdentity = rtSamplerIdentity(*b.sampler);
        break;
      }
      case RtBindingKind::SampledImage:
      {
        if(!b.texture)
          return fail(b, "no texture");
        n.view = rtNativeImageView(*b.texture);
        if(n.view == VK_NULL_HANDLE)
          return fail(b, "the texture has not been created");
        if(Stored* s = storedTexture(b.texture))
        {
          useStored(*s);
          n.layout = rtStorageImageUse.layout;
        }
        else
        {
          rtUseTexture(d, cmd, *b.texture, sampledUse);
          n.layout = rtSampledTextureUse.layout;
        }
        n.identity = rtTextureIdentity(*b.texture);
        break;
      }
      case RtBindingKind::Sampler:
      {
        if(!b.sampler)
          return fail(b, "no sampler");
        n.sampler = rtNativeSampler(*b.sampler);
        if(n.sampler == VK_NULL_HANDLE)
          return fail(b, "the sampler has not been created");
        rtUseSampler(cmd, *b.sampler);
        n.samplerIdentity = rtSamplerIdentity(*b.sampler);
        break;
      }
      case RtBindingKind::AccelerationStructure:
        return fail(b, "an acceleration structure is not a QRhi resource");
    }
    out.push_back(n);
  }
  return true;
}
}

#endif
