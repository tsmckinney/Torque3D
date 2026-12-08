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

#include "gfx/vulkan/gfxVKPrimitiveBuffer.h"
#include "gfx/vulkan/gfxVKDevice.h"
#include <vk_mem_alloc.h>

GFXVulkanPrimitiveBuffer::GFXVulkanPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount, GFXBufferType bufferType)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType)
{
   mVolatileStart = 0;
   mVKIndexBuffer.buffer = NULL;
   mIsFirstLock = true;
   mLocked = false;
#ifdef TORQUE_DEBUG
   mDebugGuardBuffer = NULL;
   mLockedSize = 0;
#endif
   mIndexStart = 0;
   mIndexEnd = 0;
   mLockedBuffer = NULL;
}

void GFXVulkanPrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void **indexPtr)
{
   AssertFatal(!mLocked, "GFXVulkanPrimitiveBuffer::lock - Can't lock a primitive buffer more than once!");

   mLocked = true;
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
      // Get our range now...
      AssertFatal(indexStart == 0, "Cannot get a subrange on a volatile buffer.");
      AssertFatal(indexEnd < GFX_MAX_DYNAMIC_INDICES, "Cannot get more than GFX_MAX_DYNAMIC_INDICES in a volatile buffer. Up the constant!");

      // Get the primtive buffer
      mVolatileBuffer = GFXVK->mDynamicPB;

      AssertFatal(mVolatileBuffer, "GFXD3D11PrimitiveBuffer::lock - No dynamic primitive buffer was available!");

      // We created the pool when we requested this volatile buffer, so assume it exists...
      if (mVolatileBuffer->mIndexCount + indexEnd > GFX_MAX_DYNAMIC_INDICES)
      {
         flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
         mVolatileStart = indexStart = 0;
         indexEnd = indexEnd;
      }
      else
      {
         flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
         mVolatileStart = indexStart = mVolatileBuffer->mIndexCount;
         indexEnd += mVolatileBuffer->mIndexCount;
      }

      mVolatileBuffer->mIndexCount = indexEnd + 1;
      mVKIndexBuffer = mVolatileBuffer->mVKIndexBuffer;

      break;
   }


   mIndexStart = indexStart;
   mIndexEnd = indexEnd;

   if (mBufferType == GFXBufferTypeStatic || mBufferType == GFXBufferTypeImmutable)
   {
      U32 sizeToLock = (indexEnd - indexStart) * sizeof(U16);
      *indexPtr = new U8[sizeToLock];
      mLockedBuffer = *indexPtr;
   }
   else
   {
      void* pIndexData;

      AssertFatal(vmaMapMemory(GFXVK->getVKAllocator(), mVKIndexBuffer.allocation, &pIndexData) == VK_SUCCESS,
         "GFXVulkanVertexBuffer::lock() - Unable to lock vertex buffer!");

      *indexPtr = (U8*)pIndexData + (indexStart * sizeof(U16));
   }

#ifdef TORQUE_DEBUG

   // Allocate a debug buffer large enough for the lock
   // plus space for over and under run guard strings.
   mLockedSize = (indexEnd - indexStart) * sizeof(U16);
   const U32 guardSize = sizeof(_PBGuardString);
   mDebugGuardBuffer = new U8[mLockedSize + (guardSize * 2)];

   // Setup the guard strings.
   dMemcpy(mDebugGuardBuffer, _PBGuardString, guardSize);
   dMemcpy(mDebugGuardBuffer + mLockedSize + guardSize, _PBGuardString, guardSize);

   // Store the real lock pointer and return our debug pointer.
   mLockedBuffer = *indexPtr;
   *indexPtr = (U16*)(mDebugGuardBuffer + guardSize);

#endif // TORQUE_DEBUG
}

void GFXVulkanPrimitiveBuffer::unlock() 
{
#ifdef TORQUE_DEBUG

   if (mDebugGuardBuffer)
   {
      const U32 guardSize = sizeof(_PBGuardString);

      // First check the guard areas for overwrites.
      AssertFatal(dMemcmp(mDebugGuardBuffer, _PBGuardString, guardSize) == 0,
         "GFXD3D11PrimitiveBuffer::unlock - Caught lock memory underrun!");
      AssertFatal(dMemcmp(mDebugGuardBuffer + mLockedSize + guardSize, _PBGuardString, guardSize) == 0,
         "GFXD3D11PrimitiveBuffer::unlock - Caught lock memory overrun!");

      // Copy the debug content down to the real PB.
      dMemcpy(mLockedBuffer, mDebugGuardBuffer + guardSize, mLockedSize);

      // Cleanup.
      delete[] mDebugGuardBuffer;
      mDebugGuardBuffer = NULL;
      //mLockedBuffer = NULL;
      mLockedSize = 0;
   }

#endif // TORQUE_DEBUG

   const U32 totalSize = this->mIndexCount * sizeof(U16);

   if (mBufferType == GFXBufferTypeStatic || mBufferType == GFXBufferTypeImmutable)
   {
      const U32 sizeLocked = (mIndexEnd * sizeof(U16)) - (mIndexStart * sizeof(U16));
      //set up the update region of the buffer
      dMemcpy(((char*)mVKIndexBuffer.allocInfo.pMappedData) + (mIndexStart * sizeof(U16)), mLockedBuffer, sizeLocked);
      //clean up the old buffer
      delete[] mLockedBuffer;
      mLockedBuffer = NULL;
   }
   else
   {
      vmaUnmapMemory(GFXVK->getVKAllocator(), mVKIndexBuffer.allocation);
   }

   mLocked = false;
   mIsFirstLock = false;
   mVolatileBuffer = NULL;
}

void GFXVulkanPrimitiveBuffer::prepare()
{
}

void GFXVulkanPrimitiveBuffer::zombify()
{
}

void GFXVulkanPrimitiveBuffer::resurrect()
{
}
