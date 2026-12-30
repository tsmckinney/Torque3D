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

#include "gfx/vulkan/gfxVKTextureObject.h"
#include <vk_mem_alloc.h>

#include "gfx/gfxDevice.h"
#include "gfx/gfxTextureObject.h"

GFXVulkanTextureObject::GFXVulkanTextureObject(GFXDevice * aDevice, GFXTextureProfile *profile, const U32 arraySize) :
   GFXTextureObject(aDevice, profile) 
{
   isManaged = false;
   mProfile = profile;
   mTextureSize.set( 0, 0, 0 );
   mArraySize = arraySize;
   mRowPitch = 0;
}

GFXVulkanTextureObject::~GFXVulkanTextureObject() 
{ 
   kill(); 
}

#ifdef TORQUE_DEBUG
void GFXVulkanTextureObject::pureVirtualCrash()
{
}
#endif

GFXLockedRect* GFXVulkanTextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   AssertFatal(!mLocked, "GFXVulkanTextureObject::lock - Texture is already locked!");
   AssertFatal(faceIndex < 6 || !isCubeMap(), "GFXVulkanTextureObject::lock - Invalid cubemap face index!");

   // Ensure staging texture exists and matches size
   if (!mStagingTex.isValid() ||
      mStagingTex->getWidth() != getWidth() ||
      mStagingTex->getHeight() != getHeight() ||
      mStagingTex->getDepth() != getDepth())
   {
      mStagingTex.set(getWidth(), getHeight(), mFormat, &GFXSystemMemTextureProfile,
         avar("%s() - stagingTex", __FUNCTION__));
   }

   void* mapInfo;
   dMemset(mapInfo, 0, mipLevel + faceIndex * getMipLevels());

   mRowPitch = mipLevel + faceIndex * getMipLevels();

   GFXVulkanTextureObject* staging = (GFXVulkanTextureObject*)&(*mStagingTex);
   AssertFatal(vmaMapMemory(GFXVK->getVKAllocator(), *staging->mTexture.allocation, &mapInfo) == VK_SUCCESS,
      "GFXVulkanTextureObject::lock() - Unable to lock texture object!");

   const bool is3D = mStagingTex->getDepth() != 0;
   const U32 width = mTextureSize.x >> mipLevel;
   const U32 height = mTextureSize.y >> mipLevel;
   const U32 depth = is3D ? mTextureSize.z >> mipLevel : 1;
   U32 offset = 0;

   if (inRect)
   {
      AssertFatal(inRect->point.x + inRect->extent.x <= width, "GFXVulkanTextureObject::lock - Invalid lock rect width!");
      AssertFatal(inRect->point.y + inRect->extent.y <= height, "GFXVulkanTextureObject::lock - Invalid lock rect height!");

      /*mLockBox.top = inRect->point.y;
      mLockBox.left = inRect->point.x;
      mLockBox.right = inRect->point.x + inRect->extent.x;
      mLockBox.bottom = inRect->point.y + inRect->extent.y;
      mLockBox.back = depth;
      mLockBox.front = 0;*/

      //calculate offset
      offset = inRect->point.x * getFormatByteSize() + inRect->point.y * mRowPitch;
   }
   else
   {
      /*mLockBox.top = 0;
      mLockBox.left = 0;
      mLockBox.right = width;
      mLockBox.bottom = height;
      mLockBox.back = depth;
      mLockBox.front = 0;*/

   }

   mLocked = true;
   //mLockRect.pBits = static_cast<U8*>(mapInfo.pData) + offset;
   //mLockRect.Pitch = mRowPitch;

   //return reinterpret_cast<GFXLockedRect*>(&mLockRect);
   return NULL;
}

void GFXVulkanTextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   AssertFatal(mLocked, "GFXD3D11TextureObject::unlock - Texture is not locked!");
   AssertFatal(faceIndex < 6 || !isCubeMap(), "Invalid cubemap face index!");

   GFXVulkanTextureObject* staging = (GFXVulkanTextureObject*)&(*mStagingTex);

   vmaUnmapMemory(GFXVK->getVKAllocator(), *staging->mTexture.allocation);

   // Copy from staging back to GPU texture
   /*D3D11DEVICECONTEXT->CopySubresourceRegion(
      mD3DTexture.Get(),
      mLockedSubresource,
      0, 0, 0,
      staging->getResource(),
      mLockedSubresource,
      &mLockBox
   );*/

   mRowPitch = 0;
   mLocked = false;
}

bool GFXVulkanTextureObject::copyToBmp(GBitmap*)
{
   return false;
}

void GFXVulkanTextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
}

void GFXVulkanTextureObject::copyTo(GFXTextureObject* dstTex)
{
}

void GFXVulkanTextureObject::generateMipMaps()
{
}

void GFXVulkanTextureObject::zombify()
{
}

void GFXVulkanTextureObject::resurrect()
{
}
