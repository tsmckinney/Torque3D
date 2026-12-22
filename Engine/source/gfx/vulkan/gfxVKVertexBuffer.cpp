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

#include "gfx/vulkan/gfxVKVertexBuffer.h"
#include <vk_mem_alloc.h>
#include "console/console.h"

//-----------------------------------------------------------------------------

#include "gfx/vulkan/gfxVKDevice.h"

GFXVulkanVertexBuffer::GFXVulkanVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertexSize, GFXBufferType bufferType)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType)
{
   mVKVolatileBuffer.buffer = NULL;
   mIsFirstLock = true;
   mClearAtFrameEnd = false;
   lockedVertexEnd = lockedVertexStart = 0;
   mLockedBuffer = NULL;
#ifdef TORQUE_DEBUG
   mDebugGuardBuffer = NULL;
#endif
   GFX->setVertexBuffer(this);
   GFX->updateStates();
}

GFXVulkanVertexBuffer::~GFXVulkanVertexBuffer()
{
   if (getOwningDevice() != NULL)
   {
      if (mBufferType != GFXBufferTypeVolatile)
      {
         //Con::printf("Destroyed vertex buffer: %s", mVKVolatileBuffer.allocInfo.pName);
         vmaDestroyBuffer(GFXVK->getVKAllocator(), mVKVolatileBuffer.buffer, mVKVolatileBuffer.allocation);
      }
   }
}


void GFXVulkanVertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void **vertexPtr)
{
   AssertFatal(lockedVertexStart == 0 && lockedVertexEnd == 0, "GFXVulkanVertexBuffer::lock - Cannot lock a buffer more than once!");

   VmaAllocationCreateFlags flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

   //TODO: Port the D3D11 flags over properly!
   switch (mBufferType)
   {
   case GFXBufferTypeImmutable:
   case GFXBufferTypeStatic:
   case GFXBufferTypeDynamic:
      flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
      break;

   case GFXBufferTypeVolatile:

      // Get or create the volatile buffer...
      mVolatileBuffer = GFXVK->findVBPool(&mVertexFormat, vertexEnd);

      if (!mVolatileBuffer)
         mVolatileBuffer = GFXVK->createVBPool(&mVertexFormat, mVertexSize);

      mVKVolatileBuffer = mVolatileBuffer->mVKVolatileBuffer;

      // Get our range now...
      AssertFatal(vertexStart == 0, "GFXVulkanVertexBuffer::lock - Cannot get a subrange on a volatile buffer.");
      AssertFatal(vertexEnd <= GFX_MAX_DYNAMIC_VERTS, "GFXVulkanVertexBuffer::lock - Cannot get more than GFX_MAX_DYNAMIC_VERTS in a volatile buffer. Up the constant!");
      AssertFatal(mVolatileBuffer->lockedVertexStart == 0 && mVolatileBuffer->lockedVertexEnd == 0, "GFXVulkanVertexBuffer::lock - Got more than one lock on the volatile pool.");

      // We created the pool when we requested this volatile buffer, so assume it exists...
      if (mVolatileBuffer->mNumVerts + vertexEnd > GFX_MAX_DYNAMIC_VERTS)
      {
         flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
         mVolatileStart = vertexStart = 0;
         vertexEnd = vertexEnd;
      }
      else
      {
         flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
         mVolatileStart = vertexStart = mVolatileBuffer->mNumVerts;
         vertexEnd += mVolatileBuffer->mNumVerts;
      }

      mVolatileBuffer->mNumVerts = vertexEnd + 1;

      mVolatileBuffer->lockedVertexStart = vertexStart;
      mVolatileBuffer->lockedVertexEnd = vertexEnd;
      break;
   }

   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;

   // uncomment it for debugging purpose. called many times per frame... spammy! 
   //Con::printf("%x: Locking %s range (%d - %d, %d vertices)", this, (mBufferType == GFXBufferTypeVolatile ? "volatile" : "static"), lockedVertexStart, lockedVertexEnd, lockedVertexEnd - lockedVertexStart);

   U32 sizeToLock = (vertexEnd - vertexStart) * mVertexSize;
   if (mBufferType == GFXBufferTypeStatic)
   {
      *vertexPtr = new U8[sizeToLock];
      mLockedBuffer = *vertexPtr;
   }
   else
   {
      void* pVertexData;

      AssertFatal(vmaMapMemory(GFXVK->getVKAllocator(), mVKVolatileBuffer.allocation, &pVertexData) == VK_SUCCESS,
         "GFXVulkanVertexBuffer::lock() - Unable to lock vertex buffer!");

      *vertexPtr = (U8*)pVertexData + (vertexStart * mVertexSize);
   }



#ifdef TORQUE_DEBUG

   // Allocate a debug buffer large enough for the lock
   // plus space for over and under run guard strings.
   const U32 guardSize = sizeof(_VBGuardString);
   mDebugGuardBuffer = new U8[sizeToLock + (guardSize * 2)];

   // Setup the guard strings.
   dMemcpy(mDebugGuardBuffer, _VBGuardString, guardSize);
   dMemcpy(mDebugGuardBuffer + sizeToLock + guardSize, _VBGuardString, guardSize);

   // Store the real lock pointer and return our debug pointer.
   mLockedBuffer = *vertexPtr;
   *vertexPtr = mDebugGuardBuffer + guardSize;

#endif // TORQUE_DEBUG
}

void GFXVulkanVertexBuffer::unlock() 
{
#ifdef TORQUE_DEBUG

   if (mDebugGuardBuffer)
   {
      const U32 guardSize = sizeof(_VBGuardString);
      const U32 sizeLocked = (lockedVertexEnd - lockedVertexStart) * mVertexSize;

      // First check the guard areas for overwrites.
      AssertFatal(dMemcmp(mDebugGuardBuffer, _VBGuardString, guardSize) == 0,
         "GFXD3D11VertexBuffer::unlock - Caught lock memory underrun!");
      AssertFatal(dMemcmp(mDebugGuardBuffer + sizeLocked + guardSize, _VBGuardString, guardSize) == 0,
         "GFXD3D11VertexBuffer::unlock - Caught lock memory overrun!");

      // Copy the debug content down to the real VB.
      dMemcpy(mLockedBuffer, mDebugGuardBuffer + guardSize, sizeLocked);

      // Cleanup.
      delete[] mDebugGuardBuffer;
      mDebugGuardBuffer = NULL;
      //mLockedBuffer = NULL;
   }

#endif // TORQUE_DEBUG

   if (mBufferType == GFXBufferTypeStatic)
   {
      const U32 sizeLocked = (lockedVertexEnd - lockedVertexStart) * mVertexSize;
      //update the real vb buffer
      dMemcpy(((char*)mVKVolatileBuffer.allocInfo.pMappedData) + (lockedVertexStart * mVertexSize), mLockedBuffer, sizeLocked);
      //clean up the old buffer
      mLockedBuffer = NULL;
   }
   else
   {
      vmaUnmapMemory(GFXVK->getVKAllocator(), mVKVolatileBuffer.allocation);
   }


   mIsFirstLock = false;

   //uncomment it for debugging purpose. called many times per frame... spammy!
   //Con::printf("%x: Unlocking %s range (%d - %d, %d vertices)", this, (mBufferType == GFXBufferTypeVolatile ? "volatile" : "static"), lockedVertexStart, lockedVertexEnd, lockedVertexEnd - lockedVertexStart);

   lockedVertexEnd = lockedVertexStart = 0;

   if (mVolatileBuffer.isValid())
   {
      mVolatileBuffer->lockedVertexStart = 0;
      mVolatileBuffer->lockedVertexEnd = 0;
      mVolatileBuffer = NULL;
   }
}

void GFXVulkanVertexBuffer::prepare() 
{
   VkDeviceSize offset[] = { lockedVertexStart };
   vkCmdBindVertexBuffers(GFXVK->getVKActiveCommandBuffer(), 0, 1, &mVKVolatileBuffer.buffer, offset);
}

void GFXVulkanVertexBuffer::zombify()
{
   AssertFatal(lockedVertexStart == 0 && lockedVertexEnd == 0, "GFXVulkanVertexBuffer::zombify - Cannot zombify a locked buffer!");
   //Con::printf("Zombified vertex buffer: %s", mVKVolatileBuffer.allocInfo.pName);
   vmaDestroyBuffer(GFXVK->getVKAllocator(), mVKVolatileBuffer.buffer, mVKVolatileBuffer.allocation);
}

void GFXVulkanVertexBuffer::resurrect()
{
   VkDeviceSize byteWidth = mVertexSize * mNumVerts;

   VkBufferCreateInfo bufferCI{};
   bufferCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bufferCI.size = byteWidth;
   bufferCI.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

   VmaAllocationCreateInfo vBufferAllocCI{};
   vBufferAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   vBufferAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

   AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &bufferCI, &vBufferAllocCI, &mVKVolatileBuffer.buffer, &mVKVolatileBuffer.allocation, &mVKVolatileBuffer.allocInfo) == VK_SUCCESS,
      "GFXVulkanVertexBuffer::resurrect() - Failed to reallocate dynamic vertex buffer!");
   vmaSetAllocationName(GFXVK->getVKAllocator(), mVKVolatileBuffer.allocation, String::ToString("Vertex buffer %x", this).c_str());
   vmaGetAllocationInfo(GFXVK->getVKAllocator(), mVKVolatileBuffer.allocation, &mVKVolatileBuffer.allocInfo);
   //Con::printf("Resurrected vertex buffer: %s", mVKVolatileBuffer.allocInfo.pName);
}
