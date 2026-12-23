//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#include "platform/platform.h"
#include "gfx/vulkan/gfxVKShader.h"
#include "gfx/vulkan/gfxVKHelpers.h"
#include <vk_mem_alloc.h>
#include <volk.h>

#include "core/frameAllocator.h"
#include "core/stream/fileStream.h"
#include "core/strings/stringFunctions.h"
#include "math/mPoint2.h"
#include "gfx/gfxStructs.h"
#include "console/console.h"

#define CHECK_AARG(pos, name, type) \
   static StringTableEntry attr_##name = StringTable->insert(#name); \
   if (argName == attr_##name) \
   { \
      Con::printf("CHECK_AARG - Found %s at %i", attr_##name, pos);\
      attribLocations.push_back(pos);\
/*    glBindAttribLocation(mProgram, pos, attr_##name); */\
      continue; \
   }

GFXVulkanShaderConstHandle::GFXVulkanShaderConstHandle(GFXVulkanShader* shader)
   : mShader(shader),
   mUBOUniform(false),
   mInstancingConstant(false)
{
   dMemset(&mDesc, 0, sizeof(mDesc));
   mValid = false;
}

GFXVulkanShaderConstHandle::GFXVulkanShaderConstHandle(GFXVulkanShader* shader,
   const GFXShaderConstDesc& desc)
   : mShader(shader),
   mDesc(desc),
   mUBOUniform(false),
   mInstancingConstant(false)
{
   if (desc.constType == GFXSCT_ConstBuffer)
      mValid = false;
   else
      mValid = true;
}

void GFXVulkanShaderConstHandle::reinit(const GFXShaderConstDesc& desc)
{
   mDesc = desc;
   mValid = true;
}

GFXVulkanShaderConstHandle::~GFXVulkanShaderConstHandle()
{
}

const GFXShaderConstDesc GFXVulkanShaderConstHandle::getDesc()
{
   return mDesc;
}

static U32 shaderConstTypeSize(GFXShaderConstType type)
{
   switch (type)
   {
   case GFXSCT_Float:
   case GFXSCT_Int:
   case GFXSCT_UInt:
   case GFXSCT_Bool:
   case GFXSCT_Sampler:
   case GFXSCT_SamplerCube:
   case GFXSCT_SamplerCubeArray:
   case GFXSCT_SamplerTextureArray:
      return 4;
   case GFXSCT_Float2:
   case GFXSCT_Int2:
   case GFXSCT_UInt2:
   case GFXSCT_Bool2:
      return 8;
   case GFXSCT_Float3:
   case GFXSCT_Int3:
   case GFXSCT_UInt3:
   case GFXSCT_Bool3:
      return 12;
   case GFXSCT_Float4:
   case GFXSCT_Int4:
   case GFXSCT_UInt4:
   case GFXSCT_Bool4:
      return 16;
   case GFXSCT_Float2x2:
      return 16;
   case GFXSCT_Float3x3:
      return 36;
   case GFXSCT_Float4x3:
      return 48;
   case GFXSCT_Float4x4:
      return 64;
   default:
      AssertFatal(false, "shaderConstTypeSize - Unrecognized constant type!");
      return 0;
   }
}

GFXVulkanShaderConstBuffer::GFXVulkanShaderConstBuffer(GFXVulkanShader* shader)
{
   mShader = shader;
   mWasLost = true;
   for (U32 i = 0; i < mShader.getPointer()->mUniformStorageInfo.descriptorCount; i++)
   {
      ConstantBuffer buffer;
      if (mBufferMap.tryGetValue(i, buffer)) {
         mShader.getPointer()->mUniformStorageBuffer[i].buffer = buffer.bufHandle.buffer;
         mShader.getPointer()->mUniformStorageBuffer[i].offset = 0;
         mShader.getPointer()->mUniformStorageBuffer[i].range = GFXVK->getVKPipelineInterface().mActiveVertexInputState->pVertexBindingDescriptions->stride;
      }
   }
}

GFXVulkanShaderConstBuffer::~GFXVulkanShaderConstBuffer()
{
   for (auto& pair : mBufferMap) {
      if (pair.value.bufHandle.buffer != nullptr && (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL || dStrstr(pair.value.bufHandle.allocInfo.pName, "Shader constant buffer") != NULL))
      {
         const char* name = pair.value.bufHandle.allocInfo.pName;
         if (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL)
         {
            for (GFXVulkanDevice::DeviceBufferMap::Iterator i = GFXVK->mDeviceBufferMap.begin(); i != GFXVK->mDeviceBufferMap.end();)
            {
               if (i->value.allocInfo.pName == name) {
                  GFXVK->mDeviceBufferMap.erase(i);
               }
               i++;
            }
         }
         //Con::printf("Destroyed shader buffer: %s", pair.value.bufHandle.allocInfo.pName);
         vmaDestroyBuffer(GFXVK->getVKAllocator(), pair.value.bufHandle.buffer, pair.value.bufHandle.allocation);
      }
      delete[] pair.value.data;
   }
   mBufferMap.clear();
   if (mShader && GFX)
      mShader->_unlinkBuffer(this);
}

template<typename ConstType>
void GFXVulkanShaderConstBuffer::internalSet(GFXShaderConstHandle* handle, const ConstType& param)
{
   AssertFatal(handle, "GFXVulkanShaderConstBuffer::internalSet - Handle is NULL!");
   AssertFatal(handle->isValid(), "GFXVulkanShaderConstBuffer::internalSet - Handle is not valid!");
   AssertFatal(dynamic_cast<GFXVulkanShaderConstHandle*>(handle), "GFXVulkanShaderConstBuffer::set - Incorrect const buffer type.");

   GFXVulkanShaderConstHandle* _vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(mShader == _vkHandle->mShader, "GFXVulkanShaderConstBuffer::set - Should only set handles which are owned by our shader");

   U8* basePointer;
   if (!_vkHandle->mUBOUniform)
   {
      basePointer = mSharedBuffer.data;
   }
   else
   {
      basePointer = mBufferMap[_vkHandle->mDesc.bindPoint].data;
   }

   U8* buf = basePointer + _vkHandle->mDesc.offset;

   if (_vkHandle->mInstancingConstant)
      buf = mInstPtr + _vkHandle->mDesc.offset;

   dMemcpy(buf, &param, sizeof(ConstType));
}

GFXShader* GFXVulkanShaderConstBuffer::getShader()
{
   return mShader;
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const F32 fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2F& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3F& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4F& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const PlaneF& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const LinearColorF& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const S32 fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2I& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3I& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4I& fv)
{
   internalSet(handle, fv);
}

template<typename ConstType>
void GFXVulkanShaderConstBuffer::internalSet(GFXShaderConstHandle* handle, const AlignedArray<ConstType>& fv)
{
   AssertFatal(handle, "GFXVulkanShaderConstBuffer::internalSet - Handle is NULL!");
   AssertFatal(handle->isValid(), "GFXVulkanShaderConstBuffer::internalSet - Handle is not valid!");
   AssertFatal(dynamic_cast<GFXVulkanShaderConstHandle*>(handle), "GFXVulkanShaderConstBuffer::set - Incorrect const buffer type.");

   GFXVulkanShaderConstHandle* _vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(mShader == _vkHandle->mShader, "GFXVulkanShaderConstBuffer::set - Should only set handles which are owned by our shader");
   AssertFatal(!_vkHandle->mInstancingConstant, "GFXVulkanShaderConstBuffer::set - Instancing not supported for array");

   U8* basePointer;
   if (!_vkHandle->mUBOUniform)
   {
      basePointer = mSharedBuffer.data;
   }
   else
   {
      basePointer = mBufferMap[_vkHandle->mDesc.bindPoint].data;
   }

   const U8* fvBuffer = static_cast<const U8*>(fv.getBuffer());
   for (U32 i = 0; i < fv.size(); ++i)
   {
      dMemcpy(basePointer + _vkHandle->mDesc.offset + i * sizeof(ConstType), fvBuffer, sizeof(ConstType));
      fvBuffer += fv.getElementSize();
   }
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv)
{
   internalSet(handle, fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matType)
{
   AssertFatal(handle, "GFXVulkanShaderConstBuffer::set - Handle is NULL!");
   AssertFatal(handle->isValid(), "GFXVulkanShaderConstBuffer::set - Handle is not valid!");
   AssertFatal(dynamic_cast<GFXVulkanShaderConstHandle*>(handle), "GFXVulkanShaderConstBuffer::set - Incorrect const buffer type.");

   GFXVulkanShaderConstHandle* _vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(mShader == _vkHandle->mShader, "GFXVulkanShaderConstBuffer::set - Should only set handles which are owned by our shader");
   AssertFatal(!_vkHandle->mInstancingConstant || matType == GFXSCT_Float4x4, "GFXVulkanShaderConstBuffer::set - Only support GFXSCT_Float4x4 for instancing");

   U8* basePointer;
   if (!_vkHandle->mUBOUniform)
   {
      basePointer = mSharedBuffer.data;
   }
   else
   {
      basePointer = mBufferMap[_vkHandle->mDesc.bindPoint].data;
   }

   switch (matType)
   {
   case GFXSCT_Float2x2:
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[0] = mat[0];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[1] = mat[1];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[2] = mat[4];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[3] = mat[5];
      break;
   case GFXSCT_Float3x3:
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[0] = mat[0];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[1] = mat[1];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[2] = mat[2];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[3] = mat[4];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[4] = mat[5];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[5] = mat[6];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[6] = mat[8];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[7] = mat[9];
      reinterpret_cast<F32*>(basePointer + _vkHandle->mDesc.offset)[8] = mat[10];
      break;
   case GFXSCT_Float4x3:
      dMemcpy(basePointer + _vkHandle->mDesc.offset, (const F32*)mat, (sizeof(F32) * 12));// matrix with end row chopped off
      break;
   case GFXSCT_Float4x4:
   {
      if (_vkHandle->mInstancingConstant)
      {
         MatrixF transposed;
         mat.transposeTo(transposed);
         dMemcpy(mInstPtr + _vkHandle->mDesc.offset, (const F32*)transposed, sizeof(MatrixF));
         return;
      }

      dMemcpy(basePointer + _vkHandle->mDesc.offset, (const F32*)mat, sizeof(MatrixF));
      break;
   }
   default:
      AssertFatal(false, "GFXVulkanShaderConstBuffer::set - Invalid matrix type!");
      break;
   }
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize, const GFXShaderConstType matrixType)
{
   AssertFatal(handle, "GFXVulkanShaderConstBuffer::set - Handle is NULL!");
   AssertFatal(handle->isValid(), "GFXVulkanShaderConstBuffer::set - Handle is not valid!");

   GFXVulkanShaderConstHandle* _vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(mShader == _vkHandle->mShader, "GFXVulkanShaderConstBuffer::set - Should only set handles which are owned by our shader");
   AssertFatal(!_vkHandle->mInstancingConstant, "GFXVulkanShaderConstBuffer::set - Instancing not supported for matrix arrays");

   U8* basePointer;
   if (!_vkHandle->mUBOUniform)
   {
      basePointer = mSharedBuffer.data;
   }
   else
   {
      basePointer = mBufferMap[_vkHandle->mDesc.bindPoint].data;
   }

   switch (matrixType) {
   case GFXSCT_Float4x3:
      // Copy each item with the last row chopped off
      for (S32 i = 0; i < arraySize; i++)
      {
         dMemcpy(basePointer + _vkHandle->mDesc.offset + (i * (sizeof(F32) * 12)), (F32*)(mat + i), sizeof(F32) * 12);
      }
      break;
   case GFXSCT_Float4x4:
      dMemcpy(basePointer + _vkHandle->mDesc.offset, (F32*)mat, _vkHandle->getSize());
      break;
   default:
      AssertFatal(false, "GFXVulkanShaderConstBuffer::set - setting array of non 4x4 matrices!");
      break;
   }
}

void GFXVulkanShaderConstBuffer::activate(GFXVulkanShaderConstBuffer* prevShaderBuffer)
{
   PROFILE_SCOPE(GFXVulkanShaderConstBuffer_activate);

   BufferMap lastBufferMap = mBufferMap;

   for (BufferMap::Iterator i = lastBufferMap.begin(); i != lastBufferMap.end(); ++i)
   {
      const S32 thisBufferDesc = i->key;

      // set the global buffer differently
      if (thisBufferDesc == -1)
      {
         ConstantBuffer data = mSharedBuffer;
         mShader->setConstantsFromBuffer(mSharedBuffer.data);
         continue;
      }

      ConstantBuffer& thisBuff = i->value;

      if (prevShaderBuffer && prevShaderBuffer != this)
      {
         const ConstantBuffer prevBuffer = prevShaderBuffer->mBufferMap[i->key];

         if (prevBuffer.data && !prevBuffer.isDirty)
         {
            if (prevBuffer.size != thisBuff.size)
            {
               thisBuff.isDirty = true;
            }
            else
            {
               if (dMemcmp(prevBuffer.data, thisBuff.data, thisBuff.size) != 0)
               {
                  thisBuff.isDirty = true;
               }
               else
               {
                  thisBuff.isDirty = false;
               }
            }
         }
         else
         {
            thisBuff.isDirty = true;
         }
      }
      else
      {
         thisBuff.isDirty = true;
      }

      if (thisBuff.data && thisBuff.isDirty)
      {
         VkDeviceSize uboSize{ thisBuff.size * sizeof(U16) };
         VkBufferCreateInfo uboCI{};
         uboCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
         uboCI.size = uboSize;
         uboCI.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

         VmaAllocationCreateInfo uboAllocCI{};
         uboAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
         uboAllocCI.usage = VMA_MEMORY_USAGE_AUTO;
         AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &uboCI, &uboAllocCI, &thisBuff.bufHandle.buffer, &thisBuff.bufHandle.allocation, &thisBuff.bufHandle.allocInfo) == VK_SUCCESS, 
            "GFXVulkanShaderConstBuffer::activate - Failed to allocate shader constant buffer!");

         memcpy((thisBuff.bufHandle.allocInfo).pMappedData, thisBuff.data, uboSize);
         vmaSetAllocationName(GFXVK->getVKAllocator(), thisBuff.bufHandle.allocation, String::ToString("Shader constant buffer %x for shader %s", thisBuff.bufHandle, mShader.getPointer()->mPixelFile.getFileName().c_str()).c_str());
         vmaGetAllocationInfo(GFXVK->getVKAllocator(), thisBuff.bufHandle.allocation, &thisBuff.bufHandle.allocInfo);
         //Con::printf("Created shader buffer: %s", thisBuff.bufHandle.allocInfo.pName);
      }
   }
   for (auto& pair : mBufferMap) {
      if (pair.value.bufHandle.buffer != nullptr && (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL || dStrstr(pair.value.bufHandle.allocInfo.pName, "Shader constant buffer") != NULL))
      {
         const char* name = pair.value.bufHandle.allocInfo.pName;
         if (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL)
         {
            for (GFXVulkanDevice::DeviceBufferMap::Iterator i = GFXVK->mDeviceBufferMap.begin(); i != GFXVK->mDeviceBufferMap.end();)
            {
               if (i->value.allocInfo.pName == name) {
                  GFXVK->mDeviceBufferMap.erase(i);
                  i++;
               }
               else {
                  i++;
               }
            }
         }
         //Con::printf("Destroyed shader buffer: %s", pair.value.bufHandle.allocInfo.pName);
         vmaDestroyBuffer(GFXVK->getVKAllocator(), pair.value.bufHandle.buffer, pair.value.bufHandle.allocation);
      }
      pair.value.data = nullptr;
   }
   mBufferMap.clear(); // Clear the map
  
   mBufferMap = lastBufferMap;
   mWasLost = false;
   for (U32 i = 0; i < mShader.getPointer()->mUniformStorageInfo.descriptorCount; i++)
   {
      ConstantBuffer buffer;
      if (mBufferMap.tryGetValue(i, buffer)) {
         VkDescriptorBufferInfo buffInfo{};
         buffInfo.buffer = buffer.bufHandle.buffer;
         buffInfo.offset = 0;
         buffInfo.range = GFXVK->getVKPipelineInterface().mActiveVertexInputState->pVertexBindingDescriptions->stride;
         mShader.getPointer()->mUniformStorageBuffer.insert(i, buffInfo);
      }
   }
}

void GFXVulkanShaderConstBuffer::addBuffer(const GFXShaderConstDesc desc)
{
   // if this is the global buffer set it to the highest.
   if (desc.bindPoint == -1)
   {
      // we dont create a bufferhandle for this one.
      U8* buf = new U8[desc.size];
      dMemset(buf, 0, desc.size);
      mSharedBuffer.data = buf;
      mSharedBuffer.size = desc.size;
      mSharedBuffer.isDirty = true;
   }
   else
   {
      U8* buf = new U8[desc.size];
      dMemset(buf, 0, desc.size);
      mBufferMap[desc.bindPoint].data = buf;
      mBufferMap[desc.bindPoint].size = desc.size;
      mBufferMap[desc.bindPoint].isDirty = true;

      mBufferMap[desc.bindPoint].bufHandle = GFXVK->getDeviceBuffer(desc);
   }
}

const String GFXVulkanShaderConstBuffer::describeSelf() const
{
   return String();
}

void GFXVulkanShaderConstBuffer::zombify()
{
   for (auto& pair : mBufferMap) {
      if (pair.value.bufHandle.buffer != nullptr && (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL || dStrstr(pair.value.bufHandle.allocInfo.pName, "Shader constant buffer") != NULL))
      {
         const char* name = pair.value.bufHandle.allocInfo.pName;
         if (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL)
         {
            for (GFXVulkanDevice::DeviceBufferMap::Iterator i = GFXVK->mDeviceBufferMap.begin(); i != GFXVK->mDeviceBufferMap.end();)
            {
               if (i->value.allocInfo.pName == name) {
                  GFXVK->mDeviceBufferMap.erase(i);
               }
               i++;
            }
         }
         //Con::printf("Destroyed shader buffer: %s", pair.value.bufHandle.allocInfo.pName);
         vmaDestroyBuffer(GFXVK->getVKAllocator(), pair.value.bufHandle.buffer, pair.value.bufHandle.allocation);
      }
      pair.value.data = nullptr;
   }
   mBufferMap.clear();
}

void GFXVulkanShaderConstBuffer::onShaderReload(GFXVulkanShader* shader)
{
   AssertFatal(shader == mShader, "GFXVulkanShaderConstBuffer::onShaderReload - Mismatched shaders!");

   for (auto& pair : mBufferMap) {
      if (pair.value.bufHandle.buffer != nullptr)
      {
         const char* name = pair.value.bufHandle.allocInfo.pName;
         if (dStrstr(pair.value.bufHandle.allocInfo.pName, "Device buffer") != NULL)
         {
            for (GFXVulkanDevice::DeviceBufferMap::Iterator i = GFXVK->mDeviceBufferMap.begin(); i != GFXVK->mDeviceBufferMap.end();)
            {
               if (i->value.allocInfo.pName == name) {
                  GFXVK->mDeviceBufferMap.erase(i);
                  i++;
               }
               else {
                  i++;
               }
            }
         }
         //Con::printf("Destroyed shader buffer: %s", pair.value.bufHandle.allocInfo.pName);
         vmaDestroyBuffer(GFXVK->getVKAllocator(), pair.value.bufHandle.buffer, pair.value.bufHandle.allocation);
      }
      pair.value.data = nullptr;
   }
   mBufferMap.clear(); // Clear the map

   for (GFXVulkanShader::BufferMap::Iterator i = shader->mBuffers.begin(); i != shader->mBuffers.end(); ++i)
   {
      // add our buffer descriptions to the full const buffer.
      this->addBuffer(i->value);
   }

   for (U32 i = 0; i < mShader.getPointer()->mUniformStorageInfo.descriptorCount; i++)
   {
      ConstantBuffer buffer;
      if (mBufferMap.tryGetValue(i, buffer)) {
         VkDescriptorBufferInfo buffInfo{};
         buffInfo.buffer = buffer.bufHandle.buffer;
         buffInfo.offset = 0;
         buffInfo.range = GFXVK->getVKPipelineInterface().mActiveVertexInputState->pVertexBindingDescriptions->stride;
         mShader.getPointer()->mUniformStorageBuffer.insert(i, buffInfo);
      }
   }

   mWasLost = true;
}

GFXVulkanShader::GFXVulkanShader(GFXVulkanDevice* device) :
   mVKVertexShader(nullptr),
   mVKPixelShader(nullptr),
   mVKGeometryShader(nullptr),
   mDevice(device),
   mGlobalConstBuffer(NULL),
   mGLSLVertexShader(nullptr),
   mGLSLPixelShader(nullptr),
   mGLSLGeometryShader(nullptr)
{
   mProgram = new glslang::TProgram();
   AssertFatal(glslang::InitializeProcess(), "GFXVulkanShader - Could not initialize glslang!");
}

GFXVulkanShader::~GFXVulkanShader()
{
   if (GFXVK->getVKInstance() != nullptr && mGraphicsPipeline != VK_NULL_HANDLE)
   {
      vkDeviceWaitIdle(GFXVK->getVKLogicalDevice());
      clearShaders();
   }
   Vector<GFXShaderConstBuffer*>::iterator biter = mActiveBuffers.begin();
   while(biter != mActiveBuffers.end()) {
      ((GFXVulkanShaderConstBuffer*)(*biter))->zombify();
      mActiveBuffers.erase(biter);
      biter = mActiveBuffers.begin();
   }
   mActiveBuffers.clear();
   for (auto& pair : mHandles)
   {
      if (pair.value != nullptr)
      {
         delete pair.value;
         pair.value = nullptr;
      }
   }
   mHandles.clear();

   if (mGlobalConstBuffer)
      delete[] mGlobalConstBuffer;
   glslang::FinalizeProcess();
}

void GFXVulkanShader::clearShaders()
{
   //glDeleteProgram(mProgram);
   //glDeleteShader(mVertexShader);
   //glDeleteShader(mPixelShader);
   //glDeleteShader(mGeometryShader);
   if (!GFXVK->canCurrentlyRender())
   {
      vkDestroyPipeline(GFXVK->getVKLogicalDevice(), mGraphicsPipeline, nullptr);
      vkDestroyPipelineLayout(GFXVK->getVKLogicalDevice(), mPipelineLayout, nullptr);
   }
   vkDestroyShaderModule(GFXVK->getVKLogicalDevice(), mVKVertexShader, nullptr);
   vkDestroyShaderModule(GFXVK->getVKLogicalDevice(), mVKPixelShader, nullptr);
   vkDestroyShaderModule(GFXVK->getVKLogicalDevice(), mVKGeometryShader, nullptr);
   if (mUniformStoragePool != VK_NULL_HANDLE)
   {
      vkDestroyDescriptorPool(GFXVK->getVKLogicalDevice(), mUniformStoragePool, nullptr);
   }
   if (mUniformStorageLayout != VK_NULL_HANDLE)
   {
      vkDestroyDescriptorSetLayout(GFXVK->getVKLogicalDevice(), mUniformStorageLayout, nullptr);
   }
   mVKShaderStages.clear();
}

bool GFXVulkanShader::_init()
{
   PROFILE_SCOPE(GFXVulkanShader_Init);
   // Don't initialize empty shaders.
   if (mVertexFile.isEmpty() && mPixelFile.isEmpty())
      return false;

   clearShaders();

   // Set the macros and add the global ones.
   Vector<GFXShaderMacro> macros;
   macros.merge(mMacros);
   macros.merge(smGlobalMacros);

   macros.increment();
   macros.last().name = "TORQUE_SM";
   macros.last().value = 40;
   macros.increment();
   macros.last().name = "TORQUE_VERTEX_SHADER";
   macros.last().value = "";

   Torque::Path cachePath = mVertexFile;
   cachePath.setExtension("tso");
   String macroHash;
   GFXShaderMacro::stringize(macros, &macroHash);
   macroHash = Torque::getStringHash64(macroHash);

   String fileName = cachePath.getFileName();
   glslang::TShader shader(EShLangCount);
   EShLanguage lang = EShLangCount;
   if (!mVertexFile.isEmpty())
   {
      fileName += "_" + mVertexFile.getFileName();
      lang = EShLangVertex;
   }
   if (!mPixelFile.isEmpty())
   {
      fileName += "_" + mPixelFile.getFileName();
      lang = EShLangFragment;
   }
   if (!mGeometryFile.isEmpty())
   {
      fileName += "_" + mGeometryFile.getFileName();
      lang = EShLangGeometry;
   }
   shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
   shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
   shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_4);
   shader.setAutoMapBindings(true);
   fileName += "_VK_" + macroHash;

   cachePath.setFileName(fileName);

   if (Torque::FS::IsFile(cachePath))
   {
      Torque::FS::FileNodeRef rawFile = Torque::FS::GetFileNode(mVertexFile);
      Torque::FS::FileNodeRef cachedFile = Torque::FS::GetFileNode(cachePath);

      if (rawFile != NULL && cachedFile != NULL)
      {
         if (cachedFile->getModifiedTime() >= rawFile->getModifiedTime())
         {

            FileStream fs;
            Con::printf("Cache path: %s", fileName.c_str());
            if (fs.open(cachePath, Torque::FS::File::Read))
            {
               bool linked = false;
               U32 size;
               FrameAllocatorMarker bin;
               U32 gl_format;
               fs.read(&gl_format);
               fs.read(&size);

               char* bin_data = (char*)bin.alloc(size);
               fs.read(size, bin_data);

               Con::printf("Shader gl_format: %i", gl_format);

               const TBuiltInResource* resources = GetDefaultResources();
               EShMessages messages = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);

               // TODO: Try VK_KHR_pipeline_binary!

               //linked = shader.parse(resources, 100, false, messages);

               //mProgram->addShader(&shader);

               //linked = mProgram->link(messages);

               //glProgramBinary(
               //   mProgram,
               //   gl_format,
               //   bin_data,
               //   size);


               //GLint linked;
               //glGetProgramiv(mProgram, GL_LINK_STATUS, &linked);
               if (linked == true)
               {
                  initConstantDescs();
                  initHandles();

                  // Notify Buffers we might have changed in size.
                  // If this was our first init then we won't have any activeBuffers
                  // to worry about unnecessarily calling.
                  Vector<GFXShaderConstBuffer*>::iterator biter = mActiveBuffers.begin();
                  for (; biter != mActiveBuffers.end(); biter++)
                     ((GFXVulkanShaderConstBuffer*)(*biter))->onShaderReload(this);

                  return true;
               }
            }
         }
      }
   }

   // Default to true so we're "successful" if a vertex/pixel shader wasn't specified.
   bool compiledVertexShader = true;
   bool compiledPixelShader = true;
   bool compiledGeometryShader = true;

   // Compile the vertex and pixel shaders if specified.
   if (!mVertexFile.isEmpty())
   {
      compiledVertexShader = initShader(mGLSLVertexShader, mVertexFile, GFXShaderStage::VERTEX_SHADER, macros, mProgram);
      if (!compiledVertexShader)
         return false;
   }

   if (!mPixelFile.isEmpty())
   {
      macros.last().name = "TORQUE_PIXEL_SHADER";
      compiledPixelShader = initShader(mGLSLPixelShader, mPixelFile, GFXShaderStage::PIXEL_SHADER, macros, mProgram);
      if (!compiledPixelShader)
         return false;
   }

   if (!mGeometryFile.isEmpty())
   {
      macros.last().name = "TORQUE_GEOMETRY_SHADER";
      compiledGeometryShader = initShader(mGLSLGeometryShader, mGeometryFile, GFXShaderStage::GEOMETRY_SHADER, macros, mProgram);
      if (!compiledGeometryShader)
         return false;
   }

   // Link it!
   //glLinkProgram(mProgram);
   bool link = mProgram->link((EShMessages)(EShMsgDefault));

   U32 logLength = dStrlen(mProgram->getInfoLog());
   //glGetProgramiv(mProgram, GL_INFO_LOG_LENGTH, (GLint*)&logLength);
   if (logLength)
   {
      FrameAllocatorMarker fam;
      const char* log = (char*)fam.alloc(logLength);
      log = mProgram->getInfoLog();
      //glGetProgramInfoLog(mProgram, logLength, NULL, log);

      if (link == false)
      {
         if (smLogErrors)
         {
            Con::errorf("GFXVulkanShader::init - Error linking shader program \"%s\"!", cachePath.getFileName().c_str());
            Con::errorf("%s", log);
         }
      }
      else
         if (smLogWarnings)
         {
            Con::warnf("Shader program \"%s\": %s",
               cachePath.getFileName().c_str(), log);
         }
   }

   // If glslang failed to link our shader, bail.
   if (link == false)
      return false;
   mProgram->mapIO();
   mProgram->buildReflection();

   glslang::SpvOptions spvCompileOptions;
   spvCompileOptions.optimizeSize = true;

   VkShaderStageFlags shaderStages = NULL;

   // Only compile SPIR-V for our shaders if they exist and they compiled successfully in glslang.
   // Also, grrr, why does C++ glslang rely on std vectors!?
   if (compiledVertexShader && !mVertexFile.isEmpty() && mProgram->getIntermediate(EShLangVertex))
   {
      std::vector<U32> vertexSPV;
      glslang::GlslangToSpv(*mProgram->getIntermediate(EShLangVertex), vertexSPV, nullptr, &spvCompileOptions);

      VkShaderModuleCreateInfo vShaderCreateInfo{};
      vShaderCreateInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      vShaderCreateInfo.codeSize = vertexSPV.size() * sizeof(U32);
      vShaderCreateInfo.pCode = reinterpret_cast<const U32*>(vertexSPV.data());
      vShaderCreateInfo.pNext = nullptr;
      vShaderCreateInfo.flags = 0;
      AssertISV(vkCreateShaderModule(GFXVK->getVKLogicalDevice(), &vShaderCreateInfo, nullptr, &mVKVertexShader) == VK_SUCCESS,
         String::ToString("GFXVulkanShader::init - Error creating Vulkan-side vertex shader module for \"%s\"!", mVertexFile.getFullFileName().c_str()));

      VkPipelineShaderStageCreateInfo vShaderStageInfo{};
      vShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      vShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
      vShaderStageInfo.module = mVKVertexShader;
      vShaderStageInfo.pName = "main";
      mVKShaderStages.push_back(vShaderStageInfo);

      shaderStages |= VK_SHADER_STAGE_VERTEX_BIT;
   }
   if (compiledPixelShader && !mPixelFile.isEmpty() && mProgram->getIntermediate(EShLangFragment))
   {
      std::vector<U32> pixelSPV;
      glslang::GlslangToSpv(*mProgram->getIntermediate(EShLangFragment), pixelSPV, nullptr, &spvCompileOptions);

      VkShaderModuleCreateInfo pShaderCreateInfo{};
      pShaderCreateInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      pShaderCreateInfo.codeSize = pixelSPV.size() * sizeof(U32);
      pShaderCreateInfo.pCode = reinterpret_cast<const U32*>(pixelSPV.data());
      pShaderCreateInfo.pNext = nullptr;
      pShaderCreateInfo.flags = 0;
      AssertISV(vkCreateShaderModule(GFXVK->getVKLogicalDevice(), &pShaderCreateInfo, nullptr, &mVKPixelShader) == VK_SUCCESS,
         String::ToString("GFXVulkanShader::init - Error creating Vulkan-side pixel shader module for \"%s\"!", mPixelFile.getFullFileName().c_str()));

      VkPipelineShaderStageCreateInfo pShaderStageInfo{};
      pShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      pShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
      pShaderStageInfo.module = mVKPixelShader;
      pShaderStageInfo.pName = "main";
      mVKShaderStages.push_back(pShaderStageInfo);

      shaderStages |= VK_SHADER_STAGE_FRAGMENT_BIT;
   }
   if (compiledGeometryShader && !mGeometryFile.isEmpty() && mProgram->getIntermediate(EShLangGeometry))
   {
      std::vector<U32> geoSPV;
      glslang::GlslangToSpv(*mProgram->getIntermediate(EShLangGeometry), geoSPV, nullptr, &spvCompileOptions);

      VkShaderModuleCreateInfo gShaderCreateInfo{};
      gShaderCreateInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      gShaderCreateInfo.codeSize = geoSPV.size() * sizeof(U32);
      gShaderCreateInfo.pCode = reinterpret_cast<const U32*>(geoSPV.data());
      gShaderCreateInfo.pNext = nullptr;
      gShaderCreateInfo.flags = 0;
      AssertISV(vkCreateShaderModule(GFXVK->getVKLogicalDevice(), &gShaderCreateInfo, nullptr, &mVKGeometryShader) == VK_SUCCESS,
         String::ToString("GFXVulkanShader::init - Error creating Vulkan-side geometry shader module for \"%s\"!", mGeometryFile.getFullFileName().c_str()));

      VkPipelineShaderStageCreateInfo gShaderStageInfo{};
      gShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      gShaderStageInfo.stage = VK_SHADER_STAGE_GEOMETRY_BIT;
      gShaderStageInfo.module = mVKGeometryShader;
      gShaderStageInfo.pName = "main";
      mVKShaderStages.push_back(gShaderStageInfo);

      shaderStages |= VK_SHADER_STAGE_GEOMETRY_BIT;
   }

   GFXVK->getVKPipelineInterface().mShaderStages = mVKShaderStages;

   mUniformStorageInfo.binding = 0;
   mUniformStorageInfo.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
   mUniformStorageInfo.descriptorCount = 0;
   mUniformStorageInfo.stageFlags = shaderStages;

   // TODO: Reimplement this (and the CHECK_AARG macro in general) in Vulkan later!
   U32 activeAttribs = mProgram->getNumPipeInputs();
   //glGetProgramiv(mProgram, GL_ACTIVE_ATTRIBUTES, &activeAttribs);
   if (activeAttribs > 0) {
      U32 maxLength = 0;
      for (U32 i = 0; i < activeAttribs; i++)
      {
         if (maxLength < mProgram->getPipeInput(i).name.size())
         {
            maxLength = mProgram->getPipeInput(i).name.size();
         }
      }
      //glGetProgramiv(mProgram, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, &maxLength);

      FrameTemp<const char*> tempData(maxLength+1);
      *tempData.address() = "\0";
      // Check atributes

      std::vector<U32> attribLocations;
      for (U32 i = 0; i < activeAttribs; i++)
      {
         U32 size = mProgram->getPipeInput(i).size;
         U32 type = mProgram->getPipeInput(i).glDefineType;

         *tempData.address() = mProgram->getPipeInput(i).name.c_str();
         //glGetActiveAttrib(mProgram, i, maxLength + 1, NULL, &size, &type, tempData.address());

         StringTableEntry argName = StringTable->insert(*tempData.address());

         CHECK_AARG(Torque::VK_VertexAttrib_Position, vPosition, Point4F);
         CHECK_AARG(Torque::VK_VertexAttrib_Normal, vNormal, VectorF);
         CHECK_AARG(Torque::VK_VertexAttrib_Color, vColor, Point4F);
         CHECK_AARG(Torque::VK_VertexAttrib_Tangent, vTangent, VectorF);
         CHECK_AARG(Torque::VK_VertexAttrib_TangentW, vTangentW, float);
         CHECK_AARG(Torque::VK_VertexAttrib_Binormal, vBinormal, VectorF);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord0, vTexCoord0, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord1, vTexCoord1, VectorF);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord2, vTexCoord2, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord3, vTexCoord3, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord4, vTexCoord4, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord5, vTexCoord5, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord6, vTexCoord6, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord7, vTexCoord7, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord8, vTexCoord8, Point2F);
         CHECK_AARG(Torque::VK_VertexAttrib_TexCoord9, vTexCoord9, Point2F);
      }
      VkPipelineVertexInputStateCreateInfo* pipelineState = GFXVK->getVKPipelineInterface().mActiveVertexInputState;
      std::vector<U32> vAttribLocations;
      for (S32 i = 0; i < pipelineState->vertexAttributeDescriptionCount; i++)
      {
         vAttribLocations.push_back(pipelineState->pVertexAttributeDescriptions[i].location);
      }
      for (auto attribLocation : attribLocations)
      {
         AssertFatal(std::find(vAttribLocations.begin(), vAttribLocations.end(), attribLocation) != vAttribLocations.end(), "GFXVulkanShader::_init - Vertex input state does not correspond with the attributes provided!");
      }
   }

   

   //always have OUT_col
   //glBindFragDataLocation(mProgram, 0, "OUT_col");
   // Check OUT_colN
   for (U32 i = 1; i < 4; i++)
   {
      char buffer[10];
      dSprintf(buffer, sizeof(buffer), "OUT_col%u", i);
      U32 location;
      U32 numPipeOutputs = mProgram->getNumPipeOutputs();
      for (U32 index = 0; index < numPipeOutputs; index++)
      {
         const char* testName = mProgram->getPipeOutput(index).name.c_str();
         if (dStrcmp(testName, buffer) == 0)
         {
            location = index;
         }
      }
      //GLint location = glGetFragDataLocation(mProgram, buffer);
      //if (location > 0)
      //   glBindFragDataLocation(mProgram, i, buffer);

   }

   initConstantDescs();

   VkDescriptorSetLayoutCreateInfo descSetLayoutCI{};
   descSetLayoutCI.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
   descSetLayoutCI.bindingCount = 1;
   descSetLayoutCI.pBindings = &mUniformStorageInfo;

   AssertFatal(vkCreateDescriptorSetLayout(GFXVK->getVKLogicalDevice(), &descSetLayoutCI, nullptr, &mUniformStorageLayout) == VK_SUCCESS,
      "GFXVulkanShader::init - Could not create a descriptor set layout!");

   VkDescriptorPoolSize uniformStorageSize{};
   uniformStorageSize.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
   uniformStorageSize.descriptorCount = mUniformStorageInfo.descriptorCount;
   VkDescriptorPoolCreateInfo uniformStoragePoolInfo{};
   uniformStoragePoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
   uniformStoragePoolInfo.poolSizeCount = 1;
   uniformStoragePoolInfo.pPoolSizes = &uniformStorageSize;
   uniformStoragePoolInfo.maxSets = mUniformStorageInfo.descriptorCount;
   AssertFatal(vkCreateDescriptorPool(GFXVK->getVKLogicalDevice(), &uniformStoragePoolInfo, nullptr, &mUniformStoragePool) == VK_SUCCESS,
      avar("GFXVulkanShader::init - Could not establish a descriptor pool of size %d!", mUniformStorageInfo.descriptorCount));

   std::vector<VkDescriptorSetLayout> layouts(mUniformStorageInfo.descriptorCount, mUniformStorageLayout);

   VkDescriptorSetAllocateInfo descSetAllocInfo{};
   descSetAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
   descSetAllocInfo.descriptorPool = mUniformStoragePool;
   descSetAllocInfo.descriptorSetCount = mUniformStorageInfo.descriptorCount;
   descSetAllocInfo.pSetLayouts = layouts.data();

   mUniformStorage.resize(mUniformStorageInfo.descriptorCount);
   AssertFatal(vkAllocateDescriptorSets(GFXVK->getVKLogicalDevice(), &descSetAllocInfo, mUniformStorage.data()) == VK_SUCCESS, "GFXVulkanShader::init - Could not allocate descriptor sets!");

   initHandles();

   VkPipelineLayoutCreateInfo pipelineLayoutCI{};
   pipelineLayoutCI.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
   pipelineLayoutCI.setLayoutCount = 1;
   pipelineLayoutCI.pSetLayouts = &mUniformStorageLayout;
   AssertFatal(vkCreatePipelineLayout(GFXVK->getVKLogicalDevice(), &pipelineLayoutCI, nullptr, &mPipelineLayout) == VK_SUCCESS, "GFXVulkanShader::init - Could not generate a pipeline layout!");

   AssertFatal(GFXVK->getVKPipelineInterface().canGeneratePipeline(), "GFXVulkanShader::init - Missing required features for generating a graphics pipeline to use!");

   for (U32 i = 0; i < mDevice->mShaders.size(); i++) {
      if (mDevice->mShaders[i]->getPixelShaderFile() == getPixelShaderFile())
      {
         vkDestroyPipeline(GFXVK->getVKLogicalDevice(), dynamic_cast<GFXVulkanShader*>(mDevice->mShaders[i])->mGraphicsPipeline, nullptr);
         vkDestroyPipelineLayout(GFXVK->getVKLogicalDevice(), dynamic_cast<GFXVulkanShader*>(mDevice->mShaders[i])->mPipelineLayout, nullptr);
         mDevice->mShaders[i]->destroySelf();
      }
   }

   GFXVK->getVKPipelineInterface().generatePipeline(mGraphicsPipeline, mPipelineLayout);

   // Bind our new pipeline.
   if (mDevice->canCurrentlyRender())
   {
      mDevice->setShader(this, false);
   }
   else 
   {
      mDevice->mShaders.push_back(this);
      mDevice->mCurrentShader = this;
   }

   /*U32 binaryLength;
   //glGetProgramiv(mProgram, GL_PROGRAM_BINARY_LENGTH, &binaryLength);

   if (binaryLength)
   {
      FrameAllocatorMarker bin;
      char* bin_data = (char*)bin.alloc(binaryLength);
      U32 binaryFormat;
      U32 length;
      //glGetProgramBinary(mProgram, binaryLength, &length, &binaryFormat, bin_data);
      AssertWarn(length == binaryLength, "GFXVulkanShader: Binary length does not match");

      FileStream out(FileStream::AsyncMode::Background);
      if (out.open(cachePath, Torque::FS::File::Write))
      {
         out.write(binaryFormat);
         out.write(length);
         out.write(length, bin_data);
      }
   }
   */

   // PLAN: Set up the graphics pipeline *here.* As for binaries, I'll need to see how
   // Vulkan serializes graphics pipelines.

   // Notify Buffers we might have changed in size.
   // If this was our first init then we won't have any activeBuffers
   // to worry about unnecessarily calling.
   Vector<GFXShaderConstBuffer*>::iterator biter = mActiveBuffers.begin();
   for (; biter != mActiveBuffers.end(); biter++)
      ((GFXVulkanShaderConstBuffer*)(*biter))->onShaderReload(this);

   return true;
}

void GFXVulkanShader::initConstantDescs()
{
   // clear our vectors.
   mShaderConsts.clear();

   U32 numUniforms = mProgram->getNumLiveUniformVariables();
   U32 maxNameLength = 0;
   for (U32 i = 0; i < numUniforms; i++)
   {
      if (maxNameLength < mProgram->getUniform(i).name.size())
      {
         maxNameLength = mProgram->getUniform(i).name.size();
      }
   }
   //glGetProgramiv(mProgram, GL_ACTIVE_UNIFORM_MAX_LENGTH, &maxNameLength);

   if (!maxNameLength)
      return;
   maxNameLength++;

   FrameTemp<const char*> uniformName(maxNameLength);

   // parse ubos first and add them to our table, same as in dx
   // this is required so that in the other uniform loop we dont add
   // a uniform that exists in a ubo again.
   U32 numUBOS = mProgram->getNumLiveUniformBlocks();
   //glGetProgramiv(mProgram, GL_ACTIVE_UNIFORM_BLOCKS, &numUBOS);
   for (U32 i = 0; i < numUBOS; i++) 
   {
      GFXShaderConstDesc desc;
      S32 uboNameLen = mProgram->getUniformBlock(i).name.size();
      //glGetActiveUniformBlockiv(mProgram, i, GL_UNIFORM_BLOCK_NAME_LENGTH, &uboNameLen);
      if (!uboNameLen)
         return;
      uboNameLen++;

      // get the name of the ubo for getting required data.
      FrameTemp<const char*> uboName(uboNameLen);
      *uboName.address() = mProgram->getUniformBlock(i).name.c_str();
      //glGetActiveUniformBlockName(mProgram, i, uboNameLen, NULL, uboName);
      S32 uboBinding = mProgram->getUniformBlock(i).getBinding();
      //glGetActiveUniformBlockiv(mProgram, i, GL_UNIFORM_BLOCK_BINDING, &uboBinding);
      U32 uboSize = mProgram->getUniformBlock(i).size;
      //glGetActiveUniformBlockiv(mProgram, i, GL_UNIFORM_BLOCK_DATA_SIZE, &uboSize);
      U32 numUboUniforms = mProgram->getUniformBlock(i).numMembers - 1;
      //glGetActiveUniformBlockiv(mProgram, i, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &numUboUniforms);
      S32* indices = new S32[numUboUniforms];
      for (U32 q = 0; q < numUboUniforms; q++)
      {
         indices[q] = mProgram->getUniform(q).index;
      }
      //glGetActiveUniformBlockiv(mProgram, i, GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES, indices);

      // fill out ubo desc.
      desc.name = String(*uboName.address());
      desc.bindPoint = uboBinding == 0 ? i : uboBinding;
      //glUniformBlockBinding(mProgram, i, desc.bindPoint);
      desc.size = uboSize;
      desc.constType = GFXSCT_ConstBuffer;
      desc.samplerReg = -1;

      mBuffers[desc.name] = desc;

      // loop uniforms in the ubo.
      for (U32 j = 0; j < numUboUniforms; j++)
      {
         GFXShaderConstDesc varDesc;

         U32 uniformIndex = indices[j];
         U32 size = mProgram->getUniform(j).size;
         U32 type = mProgram->getUniform(j).glDefineType;
         U32 offset = mProgram->getUniform(j).offset;
         U32 loc = mProgram->getUniform(j).layoutLocation();
         *uniformName.address() = mProgram->getUniform(j).name.c_str();
         //glGetActiveUniformsiv(mProgram, 1, (const GLuint*)&uniformIndex, GL_UNIFORM_OFFSET, &offset);
         //glGetActiveUniform(mProgram, uniformIndex, maxNameLength, NULL, &size, &type, uniformName);

         varDesc.name = *uniformName.address();
         // remove array brackets.
         varDesc.name = varDesc.name.substr(0, varDesc.name.find('['));
         // Insert $ to match D3D behavior of having a $ prepended to parameters to main.
         varDesc.name.insert(0, '$');
         varDesc.bindPoint = desc.bindPoint; // just set to the buffer bindpoint for uniforms in a ubo.
         varDesc.offset = offset;
         varDesc.arraySize = size;
         varDesc.constType = convertConstType(type);
         varDesc.size = shaderConstTypeSize(varDesc.constType) * size;
         varDesc.samplerReg = -1;
         varDesc.location = loc;
#ifdef VULKAN_DEBUG_SPEW
         Con::printf("Variable Name %s:, offset: %d, size: %d, constantDesc.Elements: %d", varDesc.name.c_str(), varDesc.offset, varDesc.size, varDesc.arraySize);
#endif
         mShaderConsts.push_back(varDesc);
         *uniformName.address() = "";
         mUniformStorageInfo.descriptorCount++;
      }
   }

   //glGetProgramiv(mProgram, GL_ACTIVE_UNIFORMS, &numUniforms);

   for (U32 i = 0; i < numUniforms; i++)
   { 
   //   // skip if this uniform is inside a ubo.
      S32 blk = mProgram->getUniformBlockIndex(i);
   //   //glGetActiveUniformsiv(mProgram, 1, (GLuint*)&i, GL_UNIFORM_BLOCK_INDEX, &blk);
      if (blk != -1)
      {
         continue;
      }
   //
      S32 size = mProgram->getUniform(i).size;
      U32 type = mProgram->getUniform(i).glDefineType;
      U32 loc = mProgram->getUniform(i).layoutLocation();
      *uniformName.address() = mProgram->getUniform(i).name.c_str();
      //glGetActiveUniform(mProgram, i, maxNameLength, NULL, &size, &type, uniformName);

      GFXShaderConstDesc desc;
      desc.name = *uniformName.address();
      // Remove array brackets from the name
      desc.name = desc.name.substr(0, desc.name.find('['));
      // Insert $ to match D3D behavior of having a $ prepended to parameters to main.
      desc.name.insert(0, '$');

      desc.bindPoint = -1;
      desc.arraySize = size;
      desc.constType = convertConstType(type);
      desc.size = shaderConstTypeSize(desc.constType) * size;
      desc.samplerReg = -1;
      desc.location = loc;
      mUniformStorageInfo.descriptorCount++;
      mShaderConsts.push_back(desc);
   }
}

GFXShaderConstType GFXVulkanShader::convertConstType(U32 constType)
{
   switch (constType)
   {
   case 0x1406: // GL_FLOAT
      return GFXSCT_Float;
      break;
   case 0x8B50: // GL_FLOAT_VEC2
      return GFXSCT_Float2;
      break;
   case 0x8B51: // GL_FLOAT_VEC3
      return GFXSCT_Float3;
      break;
   case 0x8B52: // GL_FLOAT_VEC4
      return GFXSCT_Float4;
      break;
   case 0x1404: // GL_INT
      return GFXSCT_Int;
      break;
   case 0x8B53: // GL_INT_VEC2
      return GFXSCT_Int2;
      break;
   case 0x8B54: // GL_INT_VEC3
      return GFXSCT_Int3;
      break;
   case 0x8B55: // GL_INT_VEC4
      return GFXSCT_Int4;
      break;
   case 0x1405: // GL_UNSIGNED_INT
      return GFXSCT_UInt;
      break;
   case 0x8DC6: // GL_UNSIGNED_INT_VEC2
      return GFXSCT_UInt2;
      break;
   case 0x8DC7: // GL_UNSIGNED_INT_VEC3
      return GFXSCT_UInt3;
      break;
   case 0x8DC8: // GL_UNSIGNED_INT_VEC4
      return GFXSCT_UInt4;
      break;
   case 0x8B56: // GL_BOOL
      return GFXSCT_Bool;
      break;
   case 0x8B57: // GL_BOOL_VEC2
      return GFXSCT_Bool2;
      break;
   case 0x8B58: // GL_BOOL_VEC3
      return GFXSCT_Bool3;
      break;
   case 0x8B59: // GL_BOOL_VEC4
      return GFXSCT_Bool4;
      break;
   case 0x8B5A: // GL_FLOAT_MAT2
      return GFXSCT_Float2x2;
      break;
   case 0x8B5B: // GL_FLOAT_MAT3
      return GFXSCT_Float3x3;
      break;
   case 0x8B5C: // GL_FLOAT_MAT4
      return GFXSCT_Float4x4;
      break;
   case 0x8B6A: // jamesu - columns, rows // GL_FLOAT_MAT4x3
      return GFXSCT_Float4x3;
      break;
   case 0x8B5D: // GL_SAMPLER_1D
   case 0x8B5E: // GL_SAMPLER_2D
   case 0x8B5F: // GL_SAMPLER_3D
   case 0x8B61: // GL_SAMPLER_1D_SHADOW
   case 0x8B62: // GL_SAMPLER_2D_SHADOW
      return GFXSCT_Sampler;
      break;
   case 0x8B60: // GL_SAMPLER_CUBE
      return GFXSCT_SamplerCube;
      break;
   case 0x900C: // GL_SAMPLER_CUBE_MAP_ARRAY_ARB
      return GFXSCT_SamplerCubeArray;
      break;
   case 0x8DC1: // GL_SAMPLER_2D_ARRAY
      return GFXSCT_SamplerTextureArray;
      break;
   default:
      AssertFatal(false, String::ToString("GFXVulkanShader::convertConstType - Unknown shader constant class enum %X! Please report this to a developer for them to implement it here.", constType));
      // If we don't recognize the constant don't add its description.
      break;
   }

   return GFXSCT_Unknown;
}

void GFXVulkanShader::initHandles()
{
   // Mark all existing handles as invalid.
   // Those that are found when parsing the descriptions will then be marked valid again.
   for (HandleMap::Iterator iter = mHandles.begin(); iter != mHandles.end(); ++iter)
      (iter->value)->setValid(false);


   // Loop through constants that exist in ubos.
   for (U32 i = 0; i < mShaderConsts.size(); i++)
   {
      GFXShaderConstDesc& desc = mShaderConsts[i];

      // Index element 1 of the name to skip the '$' we inserted earier.
      U32 loc;
      glslang::TObjectReflection* obj;
      U32 numUniforms = mProgram->getNumUniformVariables();
      for (U32 index = 0; index < numUniforms; index++)
      {
         const char* testName = mProgram->getUniform(index).name.c_str();
         const char* desiredName = &desc.name.c_str()[1];
         if (dStrcmp(testName, desiredName) == 0)
         {
            obj = (glslang::TObjectReflection*) & mProgram->getUniform(index);
         }
      }
      loc = obj != nullptr ? obj->layoutLocation() : -1;
      //GLint loc = glGetUniformLocation(mProgram, &desc.name.c_str()[1]);

      // The location for uniforms inside a UBO come back as -1.
      AssertFatal(loc != -1, avar("GFXVulkanShader::initHandles - Could not find uniform %s in shader program! Vert: (%s) Frag: (%s)", &desc.name.c_str()[1], mVertexFile.getFullPath().c_str(), mPixelFile.getFullPath().c_str()));

      HandleMap::Iterator handle = mHandles.find(desc.name);
      S32 sampler = -1;
      if (desc.constType == GFXSCT_Sampler ||
         desc.constType == GFXSCT_SamplerCube ||
         desc.constType == GFXSCT_SamplerCubeArray ||
         desc.constType == GFXSCT_SamplerTextureArray)
      {
         S32 idx = mSamplerNamesOrdered.find_next(desc.name);
         AssertFatal(idx != -1, String::ToString("GFXVulkanShader::initHandles - Could not find sampler %s in shader program! Vert: (%s) Frag: (%s)", desc.name, mVertexFile.getFullPath().c_str(), mPixelFile.getFullPath().c_str()));
         sampler = idx; //assignedSamplerNum++;
         desc.samplerReg = idx;
      }

      if (handle != mHandles.end())
      {
         if (desc.bindPoint == -1)
         {
            AssertFatal(loc != -1, avar("GFXVulkanShader::initHandles - Could not find uniform %s in shader program! Vert: (%s) Frag: (%s)", &desc.name.c_str()[1], mVertexFile.getFullPath().c_str(), mPixelFile.getFullPath().c_str()));
            desc.bindPoint = loc;
            mHandles[desc.name]->mUBOUniform = false;
         }
         else
         {
            mHandles[desc.name]->mUBOUniform = true;
         }

         handle->value->reinit(desc);
      }
      else
      {
         if (desc.bindPoint == -1)
         {
            AssertFatal(loc != -1, avar("GFXVulkanShader::initHandles - Could not find uniform %s in shader program! Vert: (%s) Frag: (%s)", &desc.name.c_str()[1], mVertexFile.getFullPath().c_str(), mPixelFile.getFullPath().c_str()));
            desc.bindPoint = loc;
            mHandles[desc.name] = new GFXVulkanShaderConstHandle(this, desc);
            mHandles[desc.name]->mUBOUniform = false;
         }
         else
         {
            mHandles[desc.name] = new GFXVulkanShaderConstHandle(this, desc);
            mHandles[desc.name]->mUBOUniform = true;
         }
      }
   }


   // we have a global const buffer, set it up and add it.
   U32 constBufferSize = 0;

   if (mGlobalConstBuffer)
      delete[] mGlobalConstBuffer;

   for (HandleMap::Iterator iter = mHandles.begin(); iter != mHandles.end(); ++iter)
   {
      GFXVulkanShaderConstHandle* handle = iter->value;
      if (handle->isValid() && !handle->mUBOUniform)
      {
         handle->mDesc.offset = constBufferSize;
         constBufferSize += handle->getSize();
      }
   }

   if (constBufferSize > 0)
   {
      GFXShaderConstDesc desc;
      // fill out ubo desc.
      desc.name = "Global";
      desc.bindPoint = -1;
      desc.size = constBufferSize;
      desc.constType = GFXSCT_ConstBuffer;
      desc.samplerReg = -1;

      mBuffers[desc.name] = desc;

      mGlobalConstBuffer = new U8[constBufferSize];
      dMemset(mGlobalConstBuffer, 0, constBufferSize);
   }

   // Iterate through uniforms to set sampler numbers.
   for (HandleMap::Iterator iter = mHandles.begin(); iter != mHandles.end(); ++iter)
   {
      GFXVulkanShaderConstHandle* handle = iter->value;
      if (handle->isValid() &&
         (handle->getType() == GFXSCT_Sampler ||
            handle->getType() == GFXSCT_SamplerCube ||
            handle->getType() == GFXSCT_SamplerCubeArray ||
            handle->getType() == GFXSCT_SamplerTextureArray))
      {
         // Set sampler number on our program.
         //glUniform1i(handle->mDesc.bindPoint, handle->mDesc.samplerReg);
         // Set sampler in constant buffer so it does not get unset later.
         dMemcpy(mGlobalConstBuffer + handle->mDesc.offset, &handle->mDesc.samplerReg, handle->getSize());
      }
   }

   //instancing
   if (!mInstancingFormat)
      return;

   U32 offset = 0;

   for (U32 i = 0; i < mInstancingFormat->getElementCount(); i++)
   {
      const GFXVertexElement& element = mInstancingFormat->getElement(i);

      String constName = String::ToString("$%s", element.getSemantic().c_str());

      HandleMap::Iterator handle = mHandles.find(constName);
      if (handle != mHandles.end())
      {
         AssertFatal(0, "");
      }
      else
      {
         GFXShaderConstDesc desc;
         desc.name = constName;
         desc.arraySize = 1;
         switch (element.getType())
         {
         case GFXDeclType_Float4:
            desc.constType = GFXSCT_Float4;
            break;

         default:
            desc.constType = GFXSCT_Float;
            break;
         }

         GFXVulkanShaderConstHandle* h = new GFXVulkanShaderConstHandle(this, desc);
         h->mInstancingConstant = true;
         h->mDesc.offset = offset;
         h->mUBOUniform = false;
         mHandles[constName] = h;

         offset += element.getSizeInBytes();
         ++i;

         // If this is a matrix we will have 2 or 3 more of these
         // semantics with the same name after it.
         for (; i < mInstancingFormat->getElementCount(); i++)
         {
            const GFXVertexElement& nextElement = mInstancingFormat->getElement(i);
            if (nextElement.getSemantic() != element.getSemantic())
            {
               i--;
               break;
            }
            ++desc.arraySize;
            if (desc.arraySize == 4 && desc.constType == GFXSCT_Float4)
            {
               desc.arraySize = 1;
               desc.constType = GFXSCT_Float4x4;
            }
            offset += nextElement.getSizeInBytes();
         }
      }

   }
}

GFXShaderConstHandle* GFXVulkanShader::getShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
   {
      return i->value;
   }
   else
   {
      GFXVulkanShaderConstHandle* handle = new GFXVulkanShaderConstHandle(this);
      handle->setValid(false);
      mHandles[name] = handle;

      return handle;
   }
}

GFXShaderConstHandle* GFXVulkanShader::findShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
      return i->value;
   else
   {
      return NULL;
   }
}

void GFXVulkanShader::setConstantsFromBuffer(U8* buffer)
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
   {
      GFXVulkanShaderConstHandle* handle = i->value;
      AssertFatal(handle, "GFXVulkanShader::setConstantsFromBuffer - Null handle detected!");
      // skip ubo uniforms.
      if (handle->mUBOUniform || !handle->isValid())
         continue;

      if (handle->mInstancingConstant)
         continue;

      auto globalBufferPlusOffset = mGlobalConstBuffer + handle->mDesc.offset;
      auto localBufferPlusOffset = buffer + handle->mDesc.offset;

      // Don't set if the value has not be changed.
      if (dMemcmp(mGlobalConstBuffer + handle->mDesc.offset, buffer + handle->mDesc.offset, handle->getSize()) == 0)
         continue;

      // Copy new value into our const buffer.
      dMemcpy(mGlobalConstBuffer + handle->mDesc.offset, buffer + handle->mDesc.offset, handle->getSize());

      switch (handle->mDesc.constType)
      {
      case GFXSCT_Float:
      //   glUniform1fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
      //   break;
      case GFXSCT_Float2:
      //   glUniform2fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
      //   break;
      case GFXSCT_Float3:
      //   glUniform3fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
      //   break;
      case GFXSCT_Float4:
      //   glUniform4fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
         break;
      case GFXSCT_Bool:
      case GFXSCT_Int:
         //   glUniform1iv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLint*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Bool2:
      case GFXSCT_Int2:
         //   glUniform2iv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLint*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Bool3:
      case GFXSCT_Int3:
         //   glUniform3iv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLint*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Bool4:
      case GFXSCT_Int4:
         //   glUniform4iv(handle->mDesc.bindPoint, handle->mDesc.arraySize, (GLint*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Float2x2:
         //   glUniformMatrix2fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, true, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Float3x3:
         //   glUniformMatrix3fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, true, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Float4x3:
         // NOTE: To save a transpose here we could store the matrix transposed (i.e. column major) in the constant buffer.
         // See _mesa_uniform_matrix in the mesa source for the correct transpose algorithm for a 4x3 matrix.
      //   glUniformMatrix4x3fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, true, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
         //break;
      case GFXSCT_Float4x4:
         //   glUniformMatrix4fv(handle->mDesc.bindPoint, handle->mDesc.arraySize, true, (GLfloat*)(mGlobalConstBuffer + handle->mDesc.offset));
         break;
      case GFXSCT_Sampler:
      case GFXSCT_SamplerCube:
      case GFXSCT_SamplerCubeArray:
      case GFXSCT_SamplerTextureArray:
      //   // Set sampler number on our program.
      //   glUniform1i(handle->mDesc.bindPoint, handle->mDesc.samplerReg);
         break;
      default:
         AssertFatal(0, "GFXVulkanShader::setConstantsFromBuffer - Unknown shader constant type found!");
         break;
      }

   }
}

GFXShaderConstBufferRef GFXVulkanShader::allocConstBuffer()
{
   GFXVulkanShaderConstBuffer* buffer = new GFXVulkanShaderConstBuffer(this);
   for (BufferMap::Iterator i = mBuffers.begin(); i != mBuffers.end(); ++i)
   {
      // add our buffer descriptions to the full const buffer.
      buffer->addBuffer(i->value);
   }

   buffer->registerResourceWithDevice(getOwningDevice());
   mActiveBuffers.push_back(buffer);
   return buffer;
}

void GFXVulkanShader::useProgram()
{
   if (GFXVK->canCurrentlyRender())
   {
      vkCmdBindPipeline(GFXVK->getVKActiveCommandBuffer(), VK_PIPELINE_BIND_POINT_GRAPHICS, mGraphicsPipeline);
      if (!mUniformStorage.empty())
      {
         vkCmdBindDescriptorSets(GFXVK->getVKActiveCommandBuffer(), VK_PIPELINE_BIND_POINT_GRAPHICS, mPipelineLayout, 0, 1, mUniformStorage.data(), 0, nullptr);
      }
   }
   else {
      Con::printf("Can't currently render: not binding pipeline!");
   }
}

void GFXVulkanShader::zombify()
{
   vkDeviceWaitIdle(GFXVK->getVKLogicalDevice());
   clearShaders();
   Vector<GFXShaderConstBuffer*>::iterator biter = mActiveBuffers.begin();
   while (biter != mActiveBuffers.end()) {
      ((GFXVulkanShaderConstBuffer*)(*biter))->zombify();
      biter++;
   }
}

char* GFXVulkanShader::_handleIncludes(const Torque::Path& path, FileStream* s)
{
   // TODO:  The #line pragma on GLSL takes something called a
   // "source-string-number" which it then never explains.
   //
   // The person who originally wrote these lines is working on
   // figuring out what it means and has commented the following
   // lines out on the OpenGL backend; therefore, they've also been
   // commented out here.
   //
   //String linePragma = String::ToString( "#line 1 \r\n");
   //U32 linePragmaLen = linePragma.length();

   U32 shaderLen = s->getStreamSize();
   char* buffer = (char*)dMalloc(shaderLen + 1);
   //dStrncpy( buffer, linePragma.c_str(), linePragmaLen );
   s->read(shaderLen, buffer);
   buffer[shaderLen] = 0;

   char* p = dStrstr(buffer, "#include");
   while (p)
   {
      char* q = p;
      p += 8;
      if (dIsspace(*p))
      {
         U32 n = 0;
         while (dIsspace(*p)) ++p;
         AssertFatal(*p == '"', "GFXVulkanShader::_handleIncludes - Bad #include directive!");
         ++p;
         static char includeFile[256];
         while (*p != '"')
         {
            AssertFatal(*p != 0, "GFXVulkanShader::_handleIncludes - Bad #include directive!");
            includeFile[n++] = *p++;
            AssertFatal(n < sizeof(includeFile), "GFXVulkanShader::_handleIncludes - #include directive was too long!");
         }
         ++p;
         includeFile[n] = 0;

         // First try it as a local file.
         Torque::Path includePath = Torque::Path::Join(path.getPath(), '/', includeFile);
         includePath = Torque::Path::CompressPath(includePath);

         FileStream includeStream;

         if (!includeStream.open(includePath, Torque::FS::File::Read))
         {
            // Try again assuming the path is absolute
            // and/or relative.
            includePath = String(includeFile);
            includePath = Torque::Path::CompressPath(includePath);
            if (!includeStream.open(includePath, Torque::FS::File::Read))
            {
               AssertISV(false, avar("GFXVulkanShader::_handleIncludes - Failed to open include '%s'.", includePath.getFullPath().c_str()));

               if (smLogErrors)
                  Con::errorf("GFXVulkanShader::_handleIncludes - Failed to open include '%s'.",
                     includePath.getFullPath().c_str());

               // Fail... don't return the buffer.
               dFree(buffer);
               return NULL;
            }
         }

         char* includedText = _handleIncludes(includePath, &includeStream);

         // If a sub-include fails... cleanup and return.
         if (!includedText)
         {
            dFree(buffer);
            return NULL;
         }

         // TODO: Disabled until the original writer fixes this correctly
         // and we can prove it works in Vulkan.
         //
         // Count the number of lines in the file
         // before the include.
         /*
         U32 includeLine = 0;
         {
            char* nl = dStrstr( buffer, "\n" );
            while ( nl )
            {
               includeLine++;
               nl = dStrstr( nl, "\n" );
               if(nl) ++nl;
            }
         }
         */

         String manip(buffer);
         manip.erase(q - buffer, p - q);
         String sItx(includedText);

         // TODO: Disabled until the original writer fixes this correctly
         // and we can prove it works in Vulkan.
         //
         // Add a new line pragma to restore the proper
         // file and line number after the include.
         /*
         sItx += String::ToString( "\r\n#line %d \r\n", includeLine );
         */

         dFree(includedText);
         manip.insert(q - buffer, sItx);
         char* manipBuf = dStrdup(manip.c_str());
         p = manipBuf + (q - buffer);
         dFree(buffer);
         buffer = manipBuf;
      }
      p = dStrstr(p, "#include");
   }

   return buffer;
}

bool GFXVulkanShader::_loadShaderFromStream(
   const Torque::Path& path,
   FileStream* s,
   const Vector<GFXShaderMacro>& macros,
   Vector<const char*>& buffers)
{
   // The GLSL version declaration must go first!
   const char* versionDecl = "#version 420\n";
   buffers.push_back(dStrdup(versionDecl));

   //Required extensions. These are already checked when creating the GFX adapter, if we make it this far it's supported
   const char* ssoExt = "#extension GL_ARB_separate_shader_objects : enable\n";
   buffers.push_back(dStrdup(ssoExt));
   const char* explicitAttrExt = "#extension GL_ARB_explicit_attrib_location : enable\n";
   buffers.push_back(dStrdup(explicitAttrExt));
   const char* enhancedLayoutsExt = "#extension GL_ARB_enhanced_layouts : enable\n";
   buffers.push_back(dStrdup(enhancedLayoutsExt));
   const char* pack420Ext = "#extension GL_ARB_shading_language_420pack : enable\n";
   buffers.push_back(dStrdup(pack420Ext));

   const char* cubeArrayExt = "#extension GL_ARB_texture_cube_map_array : enable\n";
   buffers.push_back(dStrdup(cubeArrayExt));

   const char* gpuShader5Ext = "#extension GL_ARB_gpu_shader5 : enable\n";
   buffers.push_back(dStrdup(gpuShader5Ext));

   const char* newLine = "\r\n";
   buffers.push_back(dStrdup(newLine));

   // Now add all the macros.
   for (U32 i = 0; i < macros.size(); i++)
   {
      if (macros[i].name.isEmpty())  // TODO VULKAN
         continue;

      String define = String::ToString("#define %s %s\n", macros[i].name.c_str(), macros[i].value.c_str());
      buffers.push_back(dStrdup(define.c_str()));
   }

   // Now finally add the shader source.
   S32 shaderLen = s->getStreamSize();
   char* buffer = _handleIncludes(path, s);
   if (!buffer)
      return false;

   buffers.push_back(buffer);
   //glShaderSource(shader, buffers.size(), (const GLchar**)const_cast<const char**>(buffers.address()), NULL);

#if defined(TORQUE_DEBUG) && defined(TORQUE_DEBUG_GFX)
   FileStream stream;
   if (!stream.open(path.getFullPath() + "_DEBUG", Torque::FS::File::Write))
   {
      AssertISV(false, avar("GFXVulkanShader::initShader - Failed to write debug shader '%s'.", path.getFullPath().c_str()));
   }

   for (S32 i = 0; i < buffers.size(); ++i)
      stream.writeText(buffers[i]);
#endif

   return true;
}

bool GFXVulkanShader::initShader(glslang::TShader* shader,
   const Torque::Path& file,
   GFXShaderStage stage,
   const Vector<GFXShaderMacro>& macros,
   glslang::TProgram* program)
{
   PROFILE_SCOPE(GFXVulkanShader_CompileShader);

   EShLanguage lang = EShLangCount;

   switch (stage)
   {
   case VERTEX_SHADER:
      lang = EShLangVertex;
      break;
   case PIXEL_SHADER:
      lang = EShLangFragment;
      break;
   case GEOMETRY_SHADER:
      lang = EShLangGeometry;
      break;
   case DOMAIN_SHADER:
      break;
   case HULL_SHADER:
      break;
   case COMPUTE_SHADER:
      break;
   default:
      break;
   }
   shader = new glslang::TShader(lang);
   shader->setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 420);
   shader->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_4);
   shader->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_6);
   shader->setEnvInputVulkanRulesRelaxed();
   shader->setGlobalUniformBinding(0);
   shader->setGlobalUniformSet(0);

   //glAttachShader(mProgram, activeShader);

   // Ok it's not in the shader gen manager, so ask Torque for it
   FileStream stream;
   if (!stream.open(file, Torque::FS::File::Read))
   {
      AssertISV(false, avar("GFXVulkanShader::initShader - Failed to open shader file '%s'.", file.getFullPath().c_str()));

      if (smLogErrors)
         Con::errorf("GFXVulkanShader::initShader - Failed to open shader file '%s'.",
            file.getFullPath().c_str());

      return false;
   }
   Vector<const char*> buffers;
   if (!_loadShaderFromStream(file, &stream, macros, buffers))
   {
      if (smLogErrors)
         Con::errorf("GFXVulkanShader::initShader - Unable to load shader from stream: '%s'.", file.getFullPath().c_str());
      return false;
   }
   String buffer = "";
   for (size_t i = 0; i < buffers.size(); i++)
   {
      buffer += buffers[(U32)i];
   }
   const char* finalBuffer = buffer.c_str();
   shader->setStrings(&finalBuffer, 1);
   const TBuiltInResource* resources = GetDefaultResources();
   EShMessages messages = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
   //compiled = shader->parse(resources, 100, true, messages);
   shader->setSourceEntryPoint("main");
   shader->setEntryPoint("main");
   bool compile = shader->parse(resources, 420, ECoreProfile, false, true, messages);
   program->addShader(shader);

   // Dump the info log to the console
   U32 logLength = 0;
   logLength = dStrlen(shader->getInfoLog());

   if (logLength > 0)
   {
      FrameAllocatorMarker fam;
      const char* log = (char*)fam.alloc(logLength);
      log = shader->getInfoLog();

      if (!compile)
      {
         if (smLogErrors)
         {
            Con::errorf("GFXVulkanShader::initShader - Error compiling shader %s! Error(s) shown below.", file.getFullPath().c_str());
            Con::errorf("%s", log);
         }
      }
      else 
      if (smLogWarnings)
         Con::warnf("GFXVulkanShader::initShader - Some warnings appeared when compiling shader %s. They read: \n%s", file.getFullPath().c_str(), log);
   }

   //return compile != GL_FALSE;
   return compile;
}

/// Returns our list of shader constants, the material can get this and just set the constants it knows about
const Vector<GFXShaderConstDesc>& GFXVulkanShader::getShaderConstDesc() const
{
   PROFILE_SCOPE(GFXVulkanShader_GetShaderConstants);
   return mShaderConsts;
}

/// Returns the alignment value for constType
U32 GFXVulkanShader::getAlignmentValue(const GFXShaderConstType constType) const
{
   // Alignment is the same thing as size for us.
   return shaderConstTypeSize(constType);
}

const String GFXVulkanShader::describeSelf() const
{
   String ret = "";
   ret += String::ToString("   Vertex Path: %s", mVertexFile.getFullPath().c_str());
   ret += String::ToString("   Pixel Path: %s", mPixelFile.getFullPath().c_str());
   ret += String::ToString("   Geometry Path: %s", mGeometryFile.getFullPath().c_str());
   ret += String::ToString("   glslang Program: %x", mProgram);
   ret += String::ToString("   Graphics Pipeline Layout: %x", mPipelineLayout);
   ret += String::ToString("   Graphics Pipeline: %x", mGraphicsPipeline);

   return ret;
}
