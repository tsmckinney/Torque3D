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

#ifndef _GFXVKWINDOWTARGET_H_
#define _GFXVKWINDOWTARGET_H_

//-----------------------------------------------------------------------------

#include "gfx/gfxTarget.h"
#include "gfx/vulkan/gfxVKDevice.h"
#include "gfx/vulkan/gfxVKEnumTranslate.h"
#include "windowManager/platformWindow.h"
#include "core/util/tVector.h"

class GFXVulkanSwapChain
{
public:
   VkSwapchainKHR mSwapchain = VK_NULL_HANDLE;
   VkExtent2D mExtent{};
   std::vector<VkImage> mSwapImages;
   std::vector<VkImageView> mSwapImageViews;
   Vector<VkFramebuffer> mSwapFramebuffers;
   VkImage mDepthImage = VK_NULL_HANDLE;
   VmaAllocation mDepthAlloc = VK_NULL_HANDLE;
   VkImageView mDepthView = VK_NULL_HANDLE;
};

class GFXVulkanWindowTarget : public GFXWindowTarget
{
   friend class GFXVulkanDevice;
public:
    GFXVulkanWindowTarget(PlatformWindow *win, GFXDevice *d);
    ~GFXVulkanWindowTarget();

    const Point2I getSize() override
    {
        return mWindow->getClientExtent();
    }

    GFXFormat getFormat() override {
       Vector<VkSurfaceFormatKHR> formats;
       U32 size = formats.size();
       vkGetPhysicalDeviceSurfaceFormatsKHR(GFXVK->getVKPhysicalDevice(), GFXVK->getVKSurface(), &size, VK_NULL_HANDLE);
       formats.setSize(size);
       vkGetPhysicalDeviceSurfaceFormatsKHR(GFXVK->getVKPhysicalDevice(), GFXVK->getVKSurface(), &size, formats.address());
       for (size_t i = 0; i < sizeof(GFXVulkanTextureFormat); i++)
       {
          if (GFXVulkanTextureFormat[i] == (U32)formats[0].format) {
             return (GFXFormat)i;
          }
       }
       return GFXFormatR8G8B8A8;
    }
    GFXFormat getDepthFormat();

    bool present() override;
    
    void resetMode() override
    {

    }

    void zombify() override {};
    void resurrect() override {};

    void createSwapChain();
    void setupRenderPassAndFramebuffer();
    void resetSwapchain();

    GFXDevice* mDevice;
    GFXVulkanSwapChain mSwapchain{};
    GFXVulkanSwapChain mLastSwapchain{};
    GFXFormat mDepthFormat = GFXFormatD32;
    VkRenderPass mMainRenderPass = VK_NULL_HANDLE;
};

#endif
