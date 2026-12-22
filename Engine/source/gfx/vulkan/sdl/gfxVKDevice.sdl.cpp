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
#if defined( TORQUE_SDL ) && !defined( TORQUE_DEDICATED )

#include "gfx/gfxCubemap.h"
#include "gfx/screenshot.h"

#include "gfx/vulkan/gfxVKDevice.h"
#include "gfx/vulkan/gfxVKEnumTranslate.h"
#include "gfx/vulkan/gfxVKVertexBuffer.h"
#include "gfx/vulkan/gfxVKPrimitiveBuffer.h"
#include "gfx/vulkan/gfxVKWindowTarget.h"
#include "gfx/vulkan/gfxVKTextureManager.h"
#include "gfx/vulkan/gfxVKTextureObject.h"
#include "gfx/vulkan/gfxVKCardProfiler.h"
#include <vk_mem_alloc.h>

#include "windowManager/sdl/sdlWindow.h"
#include "platform/platformVK.h"
#include "SDL.h"

//extern void loadGLCore();
//extern void loadGLExtensions(void* context);

void VKEnumerateVideoModes(Vector<GFXVideoMode>& outModes)
{
   S32 count = SDL_GetNumDisplayModes( 0 );
   if( count < 0)
   {
      AssertFatal(0, "");
      return;     
   }
   
   SDL_DisplayMode mode;
   for(S32 i = 0; i < count; ++i)
   {
      SDL_GetDisplayMode( 0, i, &mode);
      GFXVideoMode outMode;
      outMode.resolution.set( mode.w, mode.h );
      outMode.refreshRate = mode.refresh_rate;

      // BBP = 32 for some reason the engine knows it should be 32, but then we
      // add some extra code to break what the engine knows.
      //outMode.bitDepth = SDL_BYTESPERPIXEL( mode.format );     // sets bitdepths to 4
      //outMode.bitDepth = SDL_BITSPERPIXEL(mode.format);        // sets bitdepth to 24
      
      // hardcoded magic numbers ftw
      // This value is hardcoded in DX, probably to avoid the shenanigans going on here
      outMode.bitDepth = 32;                                   

      outMode.wideScreen = (mode.w / mode.h) > (4 / 3);
      outMode.fullScreen = true;
      
      outModes.push_back( outMode );
   }
}

void GFXVulkanDevice::enumerateAdapters( Vector<GFXAdapter*> &adapterList )
{
#ifdef TORQUE_TESTS_ENABLED
      return;
#endif

   AssertFatal( SDL_WasInit(SDL_INIT_VIDEO), "");

   PlatformVK::init(); // for hints about context creation

    // Create a dummy window & Vulkan context so that Vk functions can be used here
   SDL_Window* tempWindow =  SDL_CreateWindow(
        "",                                // window title
        SDL_WINDOWPOS_UNDEFINED,           // initial x position
        SDL_WINDOWPOS_UNDEFINED,           // initial y position
        640,                               // width, in pixels
        480,                               // height, in pixels
        SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN // flags - see below
   );
   if (!tempWindow)
   {
      const char* err = SDL_GetError();
      Con::printf(err);
      AssertFatal(0, err);
      return;
   }

   SDL_ClearError();

   //SDL_GLContext tempContext = SDL_GL_CreateContext( tempWindow );
   //if( !tempContext )
   //{
   //   const char *err = SDL_GetError();
   //   Con::printf( err );
   //   AssertFatal(0, err );
   //   return;
   //}

   SDL_ClearError();
   //SDL_GL_MakeCurrent( tempWindow, tempContext );

   const char *err = SDL_GetError();
   if( err && err[0] )
   {
      Con::printf( err );
      AssertFatal(0, err );
   }

   //check for required extensions
   //if (!gglHasExtension(ARB_texture_cube_map_array))
   //{
   //   Con::warnf("Adapater supports OpenGL 3.3 but doesnt support GL_ARB_texture_cube_map_array");
   //   return;
   //}

   //if (!gglHasExtension(ARB_gpu_shader5))
   //{
   //   Con::warnf("Adapater supports OpenGL 3.3 but doesnt support GL_ARB_gpu_shader5");
   //   return;
   //}
    
   GFXAdapter *toAdd = new GFXAdapter;
   toAdd->mIndex = 0;

   dStrcpy(toAdd->mName, "Vulkan", GFXAdapter::MaxAdapterNameLen);

   toAdd->mType = Vulkan;
   F32 shaderModel = 4.0f;
   toAdd->mCreateDeviceInstanceDelegate = mCreateDeviceInstance;

   // Enumerate all available resolutions:
   VKEnumerateVideoModes(toAdd->mAvailableModes);

   // Add to the list of available adapters.
   adapterList.push_back(toAdd);

   // Cleanup window & open gl context
   SDL_DestroyWindow( tempWindow );
}

void GFXVulkanDevice::enumerateVideoModes()
{
   mVideoModes.clear();
   VKEnumerateVideoModes(mVideoModes);
}

bool GFXVulkanDevice::beginSceneInternal()
{
   vkWaitForFences(mVKDevice, 1, &mFramesInFlightF[mWriteToWhichFrame], true, UINT64_MAX);
   vkResetFences(mVKDevice, 1, &mFramesInFlightF[mWriteToWhichFrame]);

   VkResult swapAcquisitionResult = vkAcquireNextImageKHR(GFXVK->getVKLogicalDevice(),
      dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mSwapchain,
      UINT64_MAX, mImagesAvailableS[mWriteToWhichFrame],
      VK_NULL_HANDLE, &mImageIndex);

   if (swapAcquisitionResult < VK_SUCCESS)
   {
      if (swapAcquisitionResult == VK_ERROR_OUT_OF_DATE_KHR || swapAcquisitionResult == VK_SUBOPTIMAL_KHR)
      {
         Con::printf("GFXVulkanWindowTarget::beginSceneInternal() - Swapachain out of date or suboptimal! Resetting...");
         vkDeviceWaitIdle(GFXVK->getVKLogicalDevice());
         dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->resetSwapchain();
      }
      else
      {
         AssertFatal(false, "GFXVulkanWindowTarget::beginSceneInternal() - Failed to acquire next swapchain image!");
      }
   }

   AssertFatal(vkResetCommandBuffer(GFXVK->getVKActiveCommandBuffer(), 0) == VK_SUCCESS, "GFXVulkanWindowTarget::beginSceneInternal() - Could not reset the active command buffer!");
   VkCommandBufferBeginInfo cbBeginInfo{};
   cbBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   cbBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   AssertFatal(vkBeginCommandBuffer(GFXVK->getVKActiveCommandBuffer(), &cbBeginInfo) == VK_SUCCESS, "GFXVulkanWindowTarget::beginSceneInternal() - Could not start working with the active command buffer!");
   mCanCurrentlyRender = true;

   VkImageMemoryBarrier2 swapMemBarrier{};
   swapMemBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
   swapMemBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
   swapMemBarrier.srcAccessMask = 0;
   swapMemBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
   swapMemBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   swapMemBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
   swapMemBarrier.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   swapMemBarrier.image = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mSwapImages[mImageIndex];
   swapMemBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   swapMemBarrier.subresourceRange.levelCount = 1;
   swapMemBarrier.subresourceRange.layerCount = 1;

   VkImageMemoryBarrier2 depthMemBarrier{};
   depthMemBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
   depthMemBarrier.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
   depthMemBarrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
   depthMemBarrier.dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
   depthMemBarrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
   depthMemBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
   depthMemBarrier.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   depthMemBarrier.image = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mDepthImage;
   depthMemBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
   depthMemBarrier.subresourceRange.levelCount = 1;
   depthMemBarrier.subresourceRange.layerCount = 1;

   Vector<VkImageMemoryBarrier2> outputBarriers;
   outputBarriers.push_back(swapMemBarrier);
   outputBarriers.push_back(depthMemBarrier);
   VkDependencyInfo barrierDeps{};
   barrierDeps.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
   barrierDeps.imageMemoryBarrierCount = 2;
   barrierDeps.pImageMemoryBarriers = outputBarriers.address();
   vkCmdPipelineBarrier2(GFXVK->getVKActiveCommandBuffer(), &barrierDeps);

   VkRenderingAttachmentInfo colorAttachment{};
   colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
   colorAttachment.imageView = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mSwapImageViews[mImageIndex];
   colorAttachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
   colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
   colorAttachment.clearValue.color = { 0.0f, 0.0f, 0.0f, 1.0f };

   VkRenderingAttachmentInfo depthAttachment{};
   depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
   depthAttachment.imageView = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mDepthView;
   depthAttachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
   depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
   depthAttachment.clearValue.depthStencil = { 1.0f, 0 };

   VkRenderingInfo renderingInfo{};
   renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
   renderingInfo.renderArea.extent = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mExtent;
   renderingInfo.layerCount = 1;
   renderingInfo.colorAttachmentCount = 1;
   renderingInfo.pColorAttachments = &colorAttachment;
   renderingInfo.pDepthAttachment = &depthAttachment;
   vkCmdBeginRendering(getVKActiveCommandBuffer(), &renderingInfo);

   if (mCurrentShader)
   {
      dynamic_cast<GFXVulkanShader*>(mCurrentShader)->useProgram();
   }

   return true;
}

void GFXVulkanDevice::endSceneInternal()
{
   vkCmdEndRendering(GFXVK->getVKActiveCommandBuffer());

   VkImageMemoryBarrier2 swapMemBarrier{};
   swapMemBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
   swapMemBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
   swapMemBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   swapMemBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
   swapMemBarrier.dstAccessMask = 0;
   swapMemBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
   swapMemBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
   swapMemBarrier.image = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mSwapImages[mImageIndex];
   swapMemBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   swapMemBarrier.subresourceRange.levelCount = 1;
   swapMemBarrier.subresourceRange.layerCount = 1;

   VkDependencyInfo barrierDeps{};
   barrierDeps.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
   barrierDeps.imageMemoryBarrierCount = 1;
   barrierDeps.pImageMemoryBarriers = &swapMemBarrier;
   vkCmdPipelineBarrier2(GFXVK->getVKActiveCommandBuffer(), &barrierDeps);

   mCanCurrentlyRender = false;
   vkEndCommandBuffer(GFXVK->getVKActiveCommandBuffer());

   VkCommandBuffer activeCB = GFXVK->getVKActiveCommandBuffer();

   VkSemaphoreSubmitInfo waitSInfo{};
   waitSInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
   waitSInfo.semaphore = mImagesAvailableS[mWriteToWhichFrame];
   waitSInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR;
   VkSemaphoreSubmitInfo signalSInfo{};
   signalSInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
   signalSInfo.semaphore = mRendersFinishedS[mImageIndex];
   signalSInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR;

   VkCommandBufferSubmitInfo cbSubmitInfo{};
   cbSubmitInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
   cbSubmitInfo.commandBuffer = activeCB;

   VkSubmitInfo2 submitInfo{};
   submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
   submitInfo.waitSemaphoreInfoCount = 1;
   submitInfo.pWaitSemaphoreInfos = &waitSInfo;
   submitInfo.commandBufferInfoCount = 1;
   submitInfo.pCommandBufferInfos = &cbSubmitInfo;
   submitInfo.signalSemaphoreInfoCount = 1;
   submitInfo.pSignalSemaphoreInfos = &signalSInfo;

   AssertFatal(vkQueueSubmit2(mGraphicsQueue, 1, &submitInfo, mFramesInFlightF[mWriteToWhichFrame]) == VK_SUCCESS, "GFXVulkanWindowTarget::endSceneInternal() - Failed to submit the command buffer to the graphics queue!");

   mWriteToWhichFrame = (mWriteToWhichFrame + 1) % mMaxSwapImages;

   vmaSetCurrentFrameIndex(getVKAllocator(), mImageIndex);
}

//U32 GFXVulkanDevice::getTotalVideoMemory()
//{
//   return getTotalVideoMemory_GL_EXT();
//}

//------------------------------------------------------------------------------


#endif
