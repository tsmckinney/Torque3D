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
#include "gfx/vulkan/gfxVKDevice.h"

#include "core/strings/stringFunctions.h"
#include "gfx/screenshot.h"
#include "gfx/gfxCardProfile.h"
#include "gfx/vulkan/gfxVKVertexBuffer.h"
#include "app/version.h"

#include "materials/shaderData.h"
#include "shaderGen/shaderGen.h"
#include "gfx/vulkan/gfxVKCardProfiler.h"
#include "gfx/vulkan/gfxVKCubemap.h"
#include "gfx/vulkan/gfxVKCubemapArray.h"
#include "gfx/vulkan/gfxVKEnumTranslate.h"
#include "gfx/vulkan/gfxVKHelpers.h"
#include "gfx/vulkan/gfxVKPipelineInterface.h"
#include "gfx/vulkan/gfxVKStateBlock.h"
#include "gfx/vulkan/gfxVKShader.h"
#include "gfx/vulkan/gfxVKVertexBuffer.h"
#include "gfx/vulkan/gfxVKVertexDecl.h"
#include "gfx/vulkan/gfxVKWindowTarget.h"
#include <vk_mem_alloc.h>

GFXAdapter::CreateDeviceInstanceDelegate GFXVulkanDevice::mCreateDeviceInstance(GFXVulkanDevice::createInstance); 

static VKAPI_ATTR VkBool32 VKAPI_CALL validationDebugCallback(
   VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
   VkDebugUtilsMessageTypeFlagsEXT messageType,
   const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
   void* pUserData)
{
   Con::printf("GFXVulkanDevice::<Vulkan Validation Layer> - " + (String)pCallbackData->pMessage);
   return VK_FALSE;
}
static VkResult CreateDebugUtilsMessengerEXT(VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pDebugMessenger)
{
   auto func = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
   if (func != nullptr)
   {
      return func(instance, pCreateInfo, pAllocator, pDebugMessenger);
   }
   else
   {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
   }
}
static void populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo) 
{
   createInfo = {};
   createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
   createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
   createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
   createInfo.pfnUserCallback = validationDebugCallback;
}
static void DestroyDebugUtilsMessengerEXT(VkInstance instance, VkDebugUtilsMessengerEXT debugMessenger, const VkAllocationCallbacks* pAllocator) 
{
   auto func = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
   if (func != nullptr)
   {
      func(instance, debugMessenger, pAllocator);
   }
}

//
// GFXVulkanDevice
//

GFXDevice *GFXVulkanDevice::createInstance( U32 adapterIndex )
{
   return new GFXVulkanDevice(adapterIndex);
}

void GFXVulkanDevice::setupDebugMessenger()
{
   if (!mEnableValidationLayers) return;
   
   VkDebugUtilsMessengerCreateInfoEXT createInfo{};
   populateDebugMessengerCreateInfo(createInfo);
   AssertWarn(CreateDebugUtilsMessengerEXT(mInstance, &createInfo, nullptr, &mDebugMessenger) == VK_SUCCESS,
      "GFXVulkanDevice::setupDebugMessenger() - Failed to set up a debug messenger! Please make sure your graphics card supports the VK_EXT_debug_utils extension.");
}

bool GFXVulkanDevice::checkValidationLayerSupport()
{
   uint32_t layerCount;
   vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

   Vector<VkLayerProperties> availableLayers{};
   availableLayers.setSize(layerCount);
   vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.address());
   
   for (const char* layerName : mValidationLayers) 
   {
      bool layerFound = false;

      for (const auto& layerProperties : availableLayers)
      {
         if (dStrcmp(layerName, layerProperties.layerName))
         {
            layerFound = true;
            break;
         }
      }
      if (!layerFound)
      {
         return false;
      }
   }
   return true;
}

GFXVulkanDevice::GFXVulkanDevice(U32 adapterIndex) :
   mAdapterIndex(adapterIndex)
{
   AssertFatal(volkInitialize() == VK_SUCCESS, "GFXVulkanDevice - Couldn't load Vulkan! Please make sure your graphics card supports it.");
   U32 version = volkGetInstanceVersion();
   Con::printf("Vulkan version %d.%d.%d loaded.\n",
      VK_VERSION_MAJOR(version),
      VK_VERSION_MINOR(version),
      VK_VERSION_PATCH(version));

   PlatformVK::init();
   GFXVulkanEnumTranslate::init();
   mPixelShaderVersion = 4.0f;

   mCurrentConstBuffer = NULL;
   mCurrentShader = NULL;
   mDebugMessenger = VK_NULL_HANDLE;
   mInstance = VK_NULL_HANDLE;
   mVKDevice = VK_NULL_HANDLE;
   mVKSurface = VK_NULL_HANDLE;
   mGraphicsQueue = VK_NULL_HANDLE;
   mPresentQueue = VK_NULL_HANDLE;
   mVMAllocator = VK_NULL_HANDLE;
   mPipelineCache = VK_NULL_HANDLE;
   mCMDPool = VK_NULL_HANDLE;
   mDeviceBufferMap.clear();
   mShaders.clear();
   mStateBlocks.clear();

   mValidationLayers.push_back("VK_LAYER_KHRONOS_validation");
   if (mEnableValidationLayers)
   {
      AssertFatal(checkValidationLayerSupport(),
         "GFXVulkanDevice - Vulkan validation layers were requested, but not available.");
   }
   mCurrentPB = NULL;
   mDynamicPB = NULL;

   mWriteToWhichFrame = 0;
   GFXDevice::getDeviceEventSignal().notify(this, &GFXVulkanDevice::_handleGFXEvent);
}

GFXVulkanDevice::~GFXVulkanDevice()
{
   GFXDevice::getDeviceEventSignal().remove(this, &GFXVulkanDevice::_handleGFXEvent);
   vkDeviceWaitIdle(mVKDevice);

   while (!mShaders.empty())
   {
      if (mShaders[0]->getPixVersion() > 0.0)
      {
         dynamic_cast<GFXVulkanShader*>(mShaders[0])->zombify();
      }
      mShaders.erase(mShaders.begin());
   }

   // Free device buffers
   DeviceBufferMap::Iterator bufferIter = mDeviceBufferMap.begin();
   while (!mDeviceBufferMap.isEmpty())
   {
      if (bufferIter->value.buffer != VK_NULL_HANDLE && bufferIter->key != nullptr)
      {
         //Con::printf("<Insert destruction of unform buffer %x here>", *bufferIter);
         vmaDestroyBuffer(getVKAllocator(), bufferIter->value.buffer, bufferIter->value.allocation);
      }
      mDeviceBufferMap.erase(mDeviceBufferMap.begin());
      bufferIter = mDeviceBufferMap.begin();
   }

   if (mCurrentPB != nullptr)
   {
      //Con::printf("Destroyed primitive buffer: %s", mCurrentPB->mVKIndexBuffer.allocInfo.pName);
      vmaDestroyBuffer(mVMAllocator, mCurrentPB->mVKIndexBuffer.buffer, mCurrentPB->mVKIndexBuffer.allocation);
   }

   for (U32 i = 0; i < mVolatileVBList.size(); i++)
   {
      if (mVolatileVBList[i].getPointer()->mVKVolatileBuffer.buffer != VK_NULL_HANDLE)
      {
         vmaDestroyBuffer(getVKAllocator(), mVolatileVBList[i].getPointer()->mVKVolatileBuffer.buffer, mVolatileVBList[i].getPointer()->mVKVolatileBuffer.allocation);
      }
   }

   mVolatileVBList.setSize(0);
   mDynamicPB = nullptr;

   mCurrentRT = nullptr;

   for (U32 i = 0; i < mMaxSwapImages; i++)
   {
      vkDestroySemaphore(mVKDevice, mImagesAvailableS[i], nullptr);
      vkDestroySemaphore(mVKDevice, mRendersFinishedS[i], nullptr);
      vkDestroyFence(mVKDevice, mFramesInFlightF[i], nullptr);
   }

   if (mTextureManager)
   {
      mTextureManager->zombify();
      mTextureManager->kill();
   }
   if (mCardProfiler)
      SAFE_DELETE(mCardProfiler);
   SAFE_DELETE(gScreenShot);

   vkDestroyCommandPool(mVKDevice, mCMDPool, nullptr);
   vkDestroySurfaceKHR(mInstance, mVKSurface, nullptr);
   vmaDestroyAllocator(mVMAllocator);
   vkDestroyDevice(mVKDevice, nullptr);
   if (mEnableValidationLayers)
   {
      DestroyDebugUtilsMessengerEXT(mInstance, mDebugMessenger, nullptr);
   }
   vkDestroyInstance(mInstance, nullptr);
   mInstance = nullptr;
   PlatformVK::shutdown();
   volkFinalize();
}

GFXVulkanBuffer GFXVulkanDevice::getDeviceBuffer(const GFXShaderConstDesc desc)
{
   String name(desc.name + "_" + String::ToString(desc.size));
   DeviceBufferMap::Iterator buf = mDeviceBufferMap.find(name);
   if (buf != mDeviceBufferMap.end())
   {
      return mDeviceBufferMap[name];
   }

   VkDeviceSize uboSize{ desc.size * sizeof(U16) };
   VkBufferCreateInfo uboCI{};
   uboCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   uboCI.size = uboSize;
   uboCI.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

   VmaAllocationCreateInfo uboAllocCI{};
   uboAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   uboAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

   GFXVulkanBuffer buffer;
   AssertFatal(vmaCreateBuffer(getVKAllocator(), &uboCI, &uboAllocCI, &buffer.buffer, &buffer.allocation, &buffer.allocInfo) == VK_SUCCESS, "GFXVulkanDevice::getDeviceBuffer() - Could not create a uniform buffer!");
   vmaSetAllocationName(GFXVK->getVKAllocator(), buffer.allocation, String::ToString("Device buffer %x", buffer).c_str());
   vmaGetAllocationInfo(GFXVK->getVKAllocator(), buffer.allocation, &buffer.allocInfo);
   //Con::printf("Created device buffer: %s", buffer.allocInfo.pName);
   mDeviceBufferMap.insert(name, buffer);

   return mDeviceBufferMap[name];
}

void GFXVulkanDevice::enterDebugEvent(ColorI color, const char* name)
{
   VkDebugUtilsLabelEXT labelInfo{};
   labelInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
   labelInfo.color[0] = color.red;
   labelInfo.color[1] = color.green;
   labelInfo.color[2] = color.blue;
   labelInfo.color[3] = color.alpha;
   labelInfo.pLabelName = name;
   vkCmdBeginDebugUtilsLabelEXT(GFXVK->getVKActiveCommandBuffer(), &labelInfo);
}
void GFXVulkanDevice::leaveDebugEvent()
{
   vkCmdEndDebugUtilsLabelEXT(GFXVK->getVKActiveCommandBuffer());
}

GFXVertexBuffer *GFXVulkanDevice::allocVertexBuffer( U32 numVerts, 
                                                   const GFXVertexFormat *vertexFormat,
                                                   U32 vertSize, 
                                                   GFXBufferType bufferType,
                                                   void* data ) 
{
   GFXVulkanVertexBuffer* vertexBuffer = new GFXVulkanVertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType);
   // Determine usage flags
   VmaAllocationCreateFlags flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

   vertexBuffer->mNumVerts = 0;

   // Assumptions:
   //    - static buffers are write once, use many
   //    - dynamic buffers are write many, use many
   //    - volatile buffers are write once, use once
   // You may never read from a buffer.
   //TODO: Port the D3D11 flags over properly!
   switch (bufferType)
   {
   case GFXBufferTypeImmutable:
   case GFXBufferTypeStatic:
      flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
      break;

   case GFXBufferTypeDynamic:
   case GFXBufferTypeVolatile:
      flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
      break;
   }

   // Register resource
   vertexBuffer->registerResourceWithDevice(this);

   // Create vertex buffer
   if (bufferType == GFXBufferTypeVolatile)
   {
      // NOTE: Volatile VBs are pooled and will be allocated at lock time.
      AssertFatal(numVerts <= GFX_MAX_DYNAMIC_VERTS, "GFXD3D11Device::allocVertexBuffer - Volatile vertex buffer is too big... see GFX_MAX_DYNAMIC_VERTS!");
   }
   else
   {
      // Requesting it will allocate it.
      vertexFormat->getDecl(); //-ALEX disabled to postpone until after shader is actually set...

      // Get a new buffer...
      //TODO: Port the D3D11 flags over properly!
      VkDeviceSize byteWidth = vertSize * GFX_MAX_DYNAMIC_VERTS;

      VkBufferCreateInfo bufferCI{};
      bufferCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
      bufferCI.size = byteWidth;
      bufferCI.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

      VmaAllocationCreateInfo vBufferAllocCI{};
      vBufferAllocCI.flags = flags;
      vBufferAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

      AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &bufferCI, &vBufferAllocCI, &vertexBuffer->mVKVolatileBuffer.buffer, &vertexBuffer->mVKVolatileBuffer.allocation, &vertexBuffer->mVKVolatileBuffer.allocInfo) == VK_SUCCESS,
         "GFXVulkanDevice::createVBPool() - Failed to allocate dynamic vertex buffer!");
      vmaSetAllocationName(GFXVK->getVKAllocator(), vertexBuffer->mVKVolatileBuffer.allocation, String::ToString("Vertex buffer %x (allocated)", vertexBuffer).c_str());
      vmaGetAllocationInfo(GFXVK->getVKAllocator(), vertexBuffer->mVKVolatileBuffer.allocation, &vertexBuffer->mVKVolatileBuffer.allocInfo);
      //Con::printf("Created vertex buffer: %s", vertexBuffer->mVKVolatileBuffer.allocInfo.pName);
   }

   vertexBuffer->mNumVerts = numVerts;

   if (data)
   {
      void* dest;
      vertexBuffer->lock(0, numVerts, &dest);
      dMemcpy(dest, data, vertSize * numVerts);
      vertexBuffer->unlock();
   }
   return vertexBuffer;
}

GFXPrimitiveBuffer *GFXVulkanDevice::allocPrimitiveBuffer( U32 numIndices, 
                                                         U32 numPrimitives, 
                                                         GFXBufferType bufferType,
                                                         void* data ) 
{
   GFXVulkanPrimitiveBuffer* primitiveBuffer = new GFXVulkanPrimitiveBuffer(this, numIndices, numPrimitives, bufferType);
   primitiveBuffer->registerResourceWithDevice(this);

   if (bufferType == GFXBufferTypeVolatile)
   {
      // Get it from the pool if it's a volatile...
      AssertFatal(numIndices < GFX_MAX_DYNAMIC_INDICES, "GFXVulkanDevice::allocPrimitiveBuffer - Cannot allocate that many indices in a volatile index buffer! Please increase GFX_MAX_DYNAMIC_INDICES in gfxEnums.h.");

      primitiveBuffer->mVKIndexBuffer = mDynamicPB->mVKIndexBuffer;
      primitiveBuffer->mVolatileBuffer = mDynamicPB;
   }
   else
   {
      // Otherwise, get it as a seperate buffer...
      //TODO: Port the D3D11 flags over properly!
      VkDeviceSize byteWidth = sizeof(U16) * numIndices;

      VkBufferCreateInfo bufferCI{};
      bufferCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
      bufferCI.size = byteWidth;
      bufferCI.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;

      VmaAllocationCreateInfo vBufferAllocCI{};
      vBufferAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
      vBufferAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

      AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &bufferCI, &vBufferAllocCI, &primitiveBuffer->mVKIndexBuffer.buffer, &primitiveBuffer->mVKIndexBuffer.allocation, &primitiveBuffer->mVKIndexBuffer.allocInfo) == VK_SUCCESS,
         "GFXVulkanDevice::createVBPool() - Failed to allocate dynamic index buffer!");
      vmaSetAllocationName(GFXVK->getVKAllocator(), primitiveBuffer->mVKIndexBuffer.allocation, String::ToString("Primitive buffer %x (allocated)", primitiveBuffer).c_str());
      vmaGetAllocationInfo(GFXVK->getVKAllocator(), primitiveBuffer->mVKIndexBuffer.allocation, &primitiveBuffer->mVKIndexBuffer.allocInfo);
      //Con::printf("Created primitive buffer: %s", primitiveBuffer->mVKIndexBuffer.allocInfo.pName);
   }

   if (data)
   {
      void* dest;
      primitiveBuffer->lock(0, numIndices, &dest);
      dMemcpy(dest, data, sizeof(U16) * numIndices);
      primitiveBuffer->unlock();
   }
   return primitiveBuffer;
}

GFXVertexDecl* GFXVulkanDevice::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   PROFILE_SCOPE(GFXVulkanDevice_allocVertexDecl);
   typedef Map<void*, GFXVulkanVertexDecl> GFXGLVertexDeclMap;
   static GFXGLVertexDeclMap declMap;
   GFXGLVertexDeclMap::Iterator itr = declMap.find((void*)vertexFormat->getDescription().c_str()); // description string are interned, safe to use c_str()
   if (itr != declMap.end())
      return &itr->value;

   GFXVulkanVertexDecl& decl = declMap[(void*)vertexFormat->getDescription().c_str()];
   decl.init(vertexFormat);
   return &decl;
}

void GFXVulkanDevice::setVertexDecl(const GFXVertexDecl* decl)
{
   static_cast<const GFXVulkanVertexDecl*>(decl)->prepareVertexFormat();
}

void GFXVulkanDevice::setVertexStream(U32 stream, GFXVertexBuffer* buffer)
{
   GFXVulkanVertexBuffer* vkBuffer = static_cast<GFXVulkanVertexBuffer*>(buffer);

   if (stream == 0)
   {
      if (vkBuffer && vkBuffer->mVolatileStart > 0)
         mCurrentVolatileVB = vkBuffer;
      else
         mCurrentVolatileVB = VK_NULL_HANDLE;
   }

   if (canCurrentlyRender())
   {
      VkDeviceSize offset[] = { vkBuffer && stream != 0 ? vkBuffer->mVolatileStart * vkBuffer->mVertexSize : 0 };
      GFXVulkanBuffer* buffery = vkBuffer ? &vkBuffer->mVKVolatileBuffer : new GFXVulkanBuffer();
      if (buffery->buffer != VK_NULL_HANDLE)
      {
         vkCmdBindVertexBuffers(GFXVK->getVKActiveCommandBuffer(), 0, 1, &buffery->buffer, offset);
      }
   }
}

void GFXVulkanDevice::setVertexStreamFrequency(U32 stream, U32 frequency)
{
}

GFXCubemap* GFXVulkanDevice::createCubemap()
{
   GFXVulkanCubemap* cubemap = new GFXVulkanCubemap();
   cubemap->registerResourceWithDevice(this);
   return cubemap;
};

GFXCubemapArray* GFXVulkanDevice::createCubemapArray()
{
   GFXVulkanCubemapArray* cubemapArray = new GFXVulkanCubemapArray();
   cubemapArray->registerResourceWithDevice(this);
   return cubemapArray;
};

GFXTextureArray* GFXVulkanDevice::createTextureArray()
{
   GFXVulkanTextureArray* textureArray = new GFXVulkanTextureArray();
   textureArray->registerResourceWithDevice(this);
   return textureArray;
};

GFXWindowTarget* GFXVulkanDevice::allocWindowTarget(PlatformWindow* window)
{
   GFXVulkanWindowTarget* target = new GFXVulkanWindowTarget(window, GFX);
   target->mWindow = window;
   if (!mInitialized) {
      init(window->getVideoMode(), window);
      target->createSwapChain();
   }
   return target;
}

void GFXVulkanDevice::_updateRenderTargets()
{
   if (mRTDirty || mCurrentRT->isPendingState())
   {
      if (mRTDeactivate)
      {
         mRTDeactivate->deactivate();
         mRTDeactivate = NULL;
      }

      // NOTE: The render target changes is not really accurate
      // as the GFXTextureTarget supports MRT internally.  So when
      // we activate a GFXTarget it could result in multiple calls
      // to SetRenderTarget on the actual device.
      mDeviceStatistics.mRenderTargetChanges++;

      /*GFXVulkanTextureTarget* tex = dynamic_cast<GFXVulkanTextureTarget*>(mCurrentRT.getPointer());
      if (tex)
      {
         tex->applyState();
         tex->makeActive();
      }
      else
      {*/
         GFXVulkanWindowTarget* win = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer());
         AssertFatal(win != NULL,
            "GFXVulkanDevice::_updateRenderTargets() - Invalid target subclass passed!");
         vkDeviceWaitIdle(GFXVK->getVKLogicalDevice());
         win->resetSwapchain();
         //win->makeActive();

         /*if (win->mContext != static_cast<GFXVulkanDevice*>(GFX)->mContext)
         {*/
            mRTDirty = false;
            GFX->updateStates(true);/*
         }
      }*/

      mRTDirty = false;
   }

   if (mViewportDirty)
   {
      VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo{};
      surfaceInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
      surfaceInfo.surface = GFXVK->getVKSurface();
      VkSurfaceCapabilities2KHR surfaceCaps{};
      surfaceCaps.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
      AssertFatal(vkGetPhysicalDeviceSurfaceCapabilities2KHR(GFXVK->getVKPhysicalDevice(), &surfaceInfo, &surfaceCaps) == VK_SUCCESS,
         "GFXVulkanWindowTarget::createSwapChain() - Failed to get the surface capabilities of your graphics card! Please make sure it supports the VK_KHR_surface extension for your operating system.");

      mViewport.point.x = 0;
      mViewport.point.y = 0;
      mViewport.extent.x = surfaceCaps.surfaceCapabilities.currentExtent.width;
      mViewport.extent.y = surfaceCaps.surfaceCapabilities.currentExtent.height;
      //glViewport(mViewport.point.x, mViewport.point.y, mViewport.extent.x, mViewport.extent.y);
      mViewportDirty = false;
   }
   if (mCanCurrentlyRender)
   {
      VkViewport viewport{};

      viewport.x = mViewport.point.x;
      viewport.y = mViewport.point.y;
      viewport.width = (F32)mViewport.extent.x;
      viewport.height = (F32)mViewport.extent.y;
      viewport.minDepth = 0.0f;
      viewport.maxDepth = 1.0f;
      GFXVulkanWindowTarget* win = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer());

      VkRect2D scissor{};
      scissor.extent = win->mSwapchain.mExtent;

      vkCmdSetViewport(GFXVK->getVKActiveCommandBuffer(), 0, 1, &viewport);
      vkCmdSetScissor(GFXVK->getVKActiveCommandBuffer(), 0, 1, &scissor);
   }
}

void GFXVulkanDevice::setupGenericShaders(GenericShaderType type)
{
   AssertFatal(type != GSTargetRestore, "");

   if (mGenericShader[GSColor] == NULL)
   {
      ShaderData* shaderData;
      //shader model 4.0 is enough for the generic shaders
      const char* shaderModel = "4.0";
      shaderData = new ShaderData();
      shaderData->setField("OGLVertexShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/colorV.glsl"));
      shaderData->setField("OGLPixelShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/colorP.glsl"));
      shaderData->setField("pixVersion", shaderModel);
      shaderData->registerObject();
      mGenericShader[GSColor] = shaderData->getShader();
      mShaders.push_back(mGenericShader[GSColor]);
      mGenericShaderBuffer[GSColor] = mGenericShader[GSColor]->allocConstBuffer();
      mModelViewProjSC[GSColor] = mGenericShader[GSColor]->getShaderConstHandle("$modelView");
      Sim::getRootGroup()->addObject(shaderData);

      shaderData = new ShaderData();
      shaderData->setField("OGLVertexShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/modColorTextureV.glsl"));
      shaderData->setField("OGLPixelShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/modColorTextureP.glsl"));
      shaderData->setSamplerName("$diffuseMap", 0);
      shaderData->setField("pixVersion", shaderModel);
      shaderData->registerObject();
      mGenericShader[GSModColorTexture] = shaderData->getShader();
      mShaders.push_back(mGenericShader[GSModColorTexture]);
      mGenericShaderBuffer[GSModColorTexture] = mGenericShader[GSModColorTexture]->allocConstBuffer();
      mModelViewProjSC[GSModColorTexture] = mGenericShader[GSModColorTexture]->getShaderConstHandle("$modelView");
      Sim::getRootGroup()->addObject(shaderData);

      shaderData = new ShaderData();
      shaderData->setField("OGLVertexShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/addColorTextureV.glsl"));
      shaderData->setField("OGLPixelShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/addColorTextureP.glsl"));
      shaderData->setSamplerName("$diffuseMap", 0);
      shaderData->setField("pixVersion", shaderModel);
      shaderData->registerObject();
      mGenericShader[GSAddColorTexture] = shaderData->getShader();
      mShaders.push_back(mGenericShader[GSAddColorTexture]);
      mGenericShaderBuffer[GSAddColorTexture] = mGenericShader[GSAddColorTexture]->allocConstBuffer();
      mModelViewProjSC[GSAddColorTexture] = mGenericShader[GSAddColorTexture]->getShaderConstHandle("$modelView");
      Sim::getRootGroup()->addObject(shaderData);

      shaderData = new ShaderData();
      shaderData->setField("OGLVertexShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/textureV.glsl"));
      shaderData->setField("OGLPixelShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/gl/textureP.glsl"));
      shaderData->setSamplerName("$diffuseMap", 0);
      shaderData->setField("pixVersion", shaderModel);
      shaderData->registerObject();
      mGenericShader[GSTexture] = shaderData->getShader();
      mShaders.push_back(mGenericShader[GSTexture]);
      mGenericShaderBuffer[GSTexture] = mGenericShader[GSTexture]->allocConstBuffer();
      mModelViewProjSC[GSTexture] = mGenericShader[GSTexture]->getShaderConstHandle("$modelView");
      Sim::getRootGroup()->addObject(shaderData);

      //Force an update
      mViewportDirty = true;
      _updateRenderTargets();
   }

   MatrixF tempMatrix = mProjectionMatrix * mViewMatrix * mWorldMatrix[mWorldStackSize];
   mGenericShaderBuffer[type]->setSafe(mModelViewProjSC[type], tempMatrix);

   setShader(mGenericShader[type]);
   setShaderConstBuffer(mGenericShaderBuffer[type]);
}
GFXShader* GFXVulkanDevice::createShader()
{
   GFXVulkanShader* shader = new GFXVulkanShader(this);
   shader->registerResourceWithDevice(this);
   return shader;
}
void GFXVulkanDevice::setShader(GFXShader* shader, bool force)
{
   if (mCurrentShader == shader && !force)
      return;
   if (!mCanCurrentlyRender)
      delete mCurrentShader;
   if (shader) {
      GFXVulkanShader* vkShader = static_cast<GFXVulkanShader*>(shader);
      S32 shaderIndex = -1;
      for (U32 j = 0; j < mShaders.size(); j++)
      {
         if (mShaders[j] == vkShader)
         {
            shaderIndex = j;
         }
      }
      bool isManaged = false;
      if (mDrawer)
      {
         GFXDrawUtil* drawUtil = GFX->getDrawUtil();
         isManaged = drawUtil->managesShader(shader);
      }
      if (shaderIndex == -1)
      {
         mShaders.push_back(vkShader);
         mCurrentShader = mShaders[mShaders.size()-1];
      }
      else
         mCurrentShader = mShaders[shaderIndex];
   }
   else 
      setupGenericShaders();
}
void GFXVulkanDevice::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   if (buffer)
   {
      PROFILE_SCOPE(GFXVulkanDevice_setShaderConstBufferInternal);
      AssertFatal(static_cast<GFXVulkanShaderConstBuffer*>(buffer),
         "GFXVulkanDevice::setShaderConstBufferInterval - Incorrect shader const buffer type for this device!");
      GFXVulkanShaderConstBuffer* vkBuffer = static_cast<GFXVulkanShaderConstBuffer*>(buffer);

      vkBuffer->activate(mCurrentConstBuffer);
      mCurrentConstBuffer = vkBuffer;
   }
   else
   {
      mCurrentConstBuffer->~GFXVulkanShaderConstBuffer();
      mCurrentConstBuffer = NULL;
   }
}

void GFXVulkanDevice::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   // Make sure we have flushed our render target state.
   _updateRenderTargets();
   vkCmdEndRendering(getVKActiveCommandBuffer());

   VkClearColorValue clearColor = { color.red, color.green, color.blue, color.alpha };

   VkImageSubresourceRange imageRange{};
   imageRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   imageRange.baseMipLevel = 0;
   imageRange.baseArrayLayer = 0;
   imageRange.layerCount = 1;
   imageRange.levelCount = 1;

   VkRenderingAttachmentInfo colorAttachment{};
   colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
   colorAttachment.imageView = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mSwapImageViews[mImageIndex];
   colorAttachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
   colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
   if (flags & GFXClearTarget)
   {
      colorAttachment.clearValue.color = clearColor;
   }

   VkRenderingAttachmentInfo depthAttachment{};
   depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
   depthAttachment.imageView = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mDepthView;
   depthAttachment.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
   depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
   depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
   if (flags & GFXClearZBuffer || flags & GFXClearStencil) {
      depthAttachment.clearValue.depthStencil = { z, stencil };
   }

   VkRenderingInfo renderingInfo{};
   renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
   renderingInfo.renderArea.extent = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer())->mSwapchain.mExtent;
   renderingInfo.layerCount = 1;
   renderingInfo.colorAttachmentCount = 1;
   renderingInfo.pColorAttachments = &colorAttachment;
   renderingInfo.pDepthAttachment = &depthAttachment;
   vkCmdBeginRendering(getVKActiveCommandBuffer(), &renderingInfo);
}

void GFXVulkanDevice::init( const GFXVideoMode &mode, PlatformWindow *window )
{
   // Version number is major * 1000 + minor * 100 + revision * 10...
   VkApplicationInfo appInfo{};
   appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
   appInfo.pApplicationName = TORQUE_APP_NAME;
   appInfo.applicationVersion = VK_MAKE_VERSION(floor(TORQUE_APP_VERSION / 1000), floor(TORQUE_APP_VERSION / 100), floor(TORQUE_APP_VERSION / 10));
   appInfo.pEngineName = getEngineProductString();
   appInfo.engineVersion = VK_MAKE_VERSION(floor(TORQUE_GAME_ENGINE / 1000), floor(TORQUE_GAME_ENGINE / 100), floor(TORQUE_GAME_ENGINE / 10));
   appInfo.apiVersion = VK_API_VERSION_1_4;

   VkInstanceCreateInfo createInfo{};
   createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
   createInfo.pApplicationInfo = &appInfo;

   Vector<const char*> extensions = PlatformVK::getInstanceExtensionsVK(window);

   createInfo.enabledExtensionCount = (uint32_t)extensions.size();
   createInfo.ppEnabledExtensionNames = extensions.address();

   if (mEnableValidationLayers)
   {
      VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
      createInfo.enabledLayerCount = static_cast<uint32_t>(mValidationLayers.size());
      createInfo.ppEnabledLayerNames = mValidationLayers.address();
      populateDebugMessengerCreateInfo(debugCreateInfo);
      createInfo.pNext = (VkDebugUtilsMessengerCreateInfoEXT*)&debugCreateInfo;
   }
   else
   {
      createInfo.enabledLayerCount = 0;
      createInfo.ppEnabledLayerNames = nullptr;
      createInfo.pNext = nullptr;
   }

   AssertFatal(vkCreateInstance(&createInfo, NULL, &mInstance) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to create Vulkan instance!");
      
   volkLoadInstance(mInstance);

   AssertFatal(PlatformVK::createSurfaceVK(window, mInstance, &mVKSurface),
      "GFXVulkanDevice::init - Failed to create Vulkan surface!");
   mClip.set(0, 0, 800, 800);
   mTextureManager = new GFXVulkanTextureManager();
   gScreenShot = new ScreenShot();
   mCardProfiler = new GFXVulkanCardProfiler();
   GFXVulkanCardProfiler* vkCardProfiler = static_cast<GFXVulkanCardProfiler*>(mCardProfiler);
   vkCardProfiler->findPhysicalDevice(mVKSurface);
   mCardProfiler->init();

   GFXVulkanQueueFamilyIndices queueFamilies;
   queueFamilies.generateQFIndices(vkCardProfiler->mPhysicalDevice, mVKSurface);

   Vector<VkDeviceQueueCreateInfo> queueCreateInfos{};
   Vector<U32> uniqueQueueFamilies;
   uniqueQueueFamilies.push_back_unique(queueFamilies.mGraphicsFamily.mIndex);
   uniqueQueueFamilies.push_back_unique(queueFamilies.mPresentFamily.mIndex);
   F32 queuePriority = 1.0f;
   for (U32 queueFamily : uniqueQueueFamilies)
   {
      VkDeviceQueueCreateInfo queueCreateInfo{};
      queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      queueCreateInfo.queueFamilyIndex = queueFamilies.mGraphicsFamily.mIndex;
      queueCreateInfo.queueCount = 1;
      queueCreateInfo.pQueuePriorities = &queuePriority;
      queueCreateInfos.push_back(queueCreateInfo);
   }

   Vector<const char*> logDevExts;
   logDevExts.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_SPIRV_1_4_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
   logDevExts.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
   logDevExts.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
   logDevExts.push_back(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
   logDevExts.push_back(VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
   logDevExts.push_back(VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME);

   VkPhysicalDeviceVulkan13Features vk13feats{};
   vk13feats.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
   vk13feats.synchronization2 = VK_TRUE;
   vk13feats.dynamicRendering = VK_TRUE;
   vk13feats.shaderDemoteToHelperInvocation = VK_TRUE;

   VkDeviceCreateInfo logicalDeviceCreateInfo{};
   logicalDeviceCreateInfo.pNext = &vk13feats;
   logicalDeviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
   logicalDeviceCreateInfo.pQueueCreateInfos = queueCreateInfos.address();
   logicalDeviceCreateInfo.queueCreateInfoCount = static_cast<U32>(queueCreateInfos.size());
   logicalDeviceCreateInfo.pEnabledFeatures = &vkCardProfiler->mDeviceFeatures.features;
   logicalDeviceCreateInfo.enabledExtensionCount = logDevExts.size();
   logicalDeviceCreateInfo.ppEnabledExtensionNames = logDevExts.address();

   AssertFatal(vkCreateDevice(vkCardProfiler->mPhysicalDevice, &logicalDeviceCreateInfo, NULL, &mVKDevice) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to create Vulkan logical device!");

   volkLoadDevice(mVKDevice);

   vkGetDeviceQueue(mVKDevice, queueFamilies.mGraphicsFamily.mIndex, 0, &mGraphicsQueue);
   vkGetDeviceQueue(mVKDevice, queueFamilies.mPresentFamily.mIndex, 0, &mPresentQueue);
   vkGetDeviceQueue(mVKDevice, queueFamilies.mComputeFamily.mIndex, 0, &mComputeQueue);

   VmaVulkanFunctions vkFunctions = {};

   VmaAllocatorCreateInfo alloCreateInfo = {};
   alloCreateInfo.vulkanApiVersion = VK_API_VERSION_1_4;
   alloCreateInfo.physicalDevice = vkCardProfiler->mPhysicalDevice;
   alloCreateInfo.device = mVKDevice;
   alloCreateInfo.instance = mInstance;
   vmaImportVulkanFunctionsFromVolk(&alloCreateInfo, &vkFunctions);
   alloCreateInfo.pVulkanFunctions = &vkFunctions;
   alloCreateInfo.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_PRIORITY_BIT;

   vmaCreateAllocator(&alloCreateInfo, &mVMAllocator);

   VkCommandPoolCreateInfo commandPoolCI{};
   commandPoolCI.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
   commandPoolCI.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
   commandPoolCI.queueFamilyIndex = queueFamilies.mGraphicsFamily.mIndex;
   AssertFatal(vkCreateCommandPool(mVKDevice, &commandPoolCI, nullptr, &mCMDPool) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to create Vulkan command pool!");

   VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo{};
   surfaceInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
   surfaceInfo.surface = GFXVK->getVKSurface();
   VkSurfaceCapabilities2KHR surfaceCaps{};
   surfaceCaps.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
   AssertFatal(vkGetPhysicalDeviceSurfaceCapabilities2KHR(GFXVK->getVKPhysicalDevice(), &surfaceInfo, &surfaceCaps) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to get the surface capabilities of your graphics card! Please make sure it supports the VK_KHR_surface extension for your operating system.");
   mMaxSwapImages = surfaceCaps.surfaceCapabilities.minImageCount >= 3 ? surfaceCaps.surfaceCapabilities.minImageCount : 3;
   mCMDBuffers.setSize(mMaxSwapImages);

   VkCommandBufferAllocateInfo commandBufferAI{};
   commandBufferAI.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
   commandBufferAI.commandPool = mCMDPool;
   commandBufferAI.commandBufferCount = mMaxSwapImages;
   AssertFatal(vkAllocateCommandBuffers(mVKDevice, &commandBufferAI, mCMDBuffers.address()) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to allocate Vulkan command buffers!");

   mImagesAvailableS.setSize(mMaxSwapImages);
   mRendersFinishedS.setSize(mMaxSwapImages);
   mFramesInFlightF.setSize(mMaxSwapImages);

   VkSemaphoreCreateInfo semaphoreCI{};
   semaphoreCI.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

   VkFenceCreateInfo fenceCI{};
   fenceCI.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
   fenceCI.flags = VK_FENCE_CREATE_SIGNALED_BIT;
   for (U32 i = 0; i < mMaxSwapImages; i++)
   {
      AssertFatal(vkCreateSemaphore(mVKDevice, &semaphoreCI, nullptr, &mImagesAvailableS[i]) == VK_SUCCESS,
         "GFXVulkanDevice::init - Failed to create one of the semaphores requested for determining image availability!");
      AssertFatal(vkCreateSemaphore(mVKDevice, &semaphoreCI, nullptr, &mRendersFinishedS[i]) == VK_SUCCESS,
         "GFXVulkanDevice::init - Failed to create one of the semaphores requested for determining when renders are finished!");
      AssertFatal(vkCreateFence(mVKDevice, &fenceCI, nullptr, &mFramesInFlightF[i]) == VK_SUCCESS,
         "GFXVulkanDevice::init - Failed to create one of the fences requested for determining when to render to a frame!");
   }

   mWriteToWhichFrame = 0;

   if (mDynamicPB == NULL)
      mDynamicPB = new GFXVulkanPrimitiveBuffer(this, 0, 0, GFXBufferTypeDynamic);

   VkDeviceSize iByteWidth = sizeof(U16) * GFX_MAX_DYNAMIC_INDICES;

   VkBufferCreateInfo bufferCI{};
   bufferCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bufferCI.size = iByteWidth;
   bufferCI.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;

   VmaAllocationCreateInfo iBufferAllocCI{};
   iBufferAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   iBufferAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

   AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &bufferCI, &iBufferAllocCI, &mDynamicPB->mVKIndexBuffer.buffer, &mDynamicPB->mVKIndexBuffer.allocation, &mDynamicPB->mVKIndexBuffer.allocInfo) == VK_SUCCESS,
      "GFXVulkanDevice::init - Failed to allocate a dynamic index buffer!");
   vmaSetAllocationName(GFXVK->getVKAllocator(), mDynamicPB->mVKIndexBuffer.allocation, String::ToString("Primitive buffer %x (startup)", mDynamicPB).c_str());
   vmaGetAllocationInfo(GFXVK->getVKAllocator(), mDynamicPB->mVKIndexBuffer.allocation, &mDynamicPB->mVKIndexBuffer.allocInfo);
   //Con::printf("Created primitive buffer: %s", mDynamicPB->mVKIndexBuffer.allocInfo.pName);

   mInitialized = true;
   deviceInited();
}

GFXStateBlockRef GFXVulkanDevice::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   GFXVulkanStateBlock* stateBlock = new GFXVulkanStateBlock(desc);
   mStateBlocks.push_back_unique(stateBlock);
   return GFXStateBlockRef(stateBlock);
}

void GFXVulkanDevice::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   AssertFatal(static_cast<GFXVulkanStateBlock*>(block), "GFXVulkanDevice::setStateBlockInternal - Incorrect stateblock type for this device!");
   GFXVulkanStateBlock* oldState = static_cast<GFXVulkanStateBlock*>(block);
   if (force)
   {
      oldState->zombify();
   }
   mCurrentStateBlock = static_cast<GFXVulkanStateBlock*>(block);
   mCurrentStateBlock->activate(oldState);
}

void GFXVulkanDevice::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
}

void GFXVulkanDevice::setClipRect(const RectI& rect)
{
   AssertFatal(mCurrentRT.isValid(), "GFXVulkanDevice::setClipRect - A render target must be set in order to do any rendering operations!");

   // Clip the rect against the renderable size.
   Point2I size = mCurrentRT->getSize();
   RectI maxRect(Point2I(0, 0), size);
   mClip = rect;
   mClip.intersect(maxRect);

   static Point4F pt;
   F32 l = F32(mClip.point.x);
   F32 r = F32(mClip.point.x + mClip.extent.x);
   F32 b = F32(mClip.point.y + mClip.extent.y);
   F32 t = F32(mClip.point.y);

   // Set up projection matrix,
   //static Point4F pt;
   pt.set(2.0f / (r - l), 0.0f, 0.0f, 0.0f);
   mProjectionMatrix.setColumn(0, pt);

   pt.set(0.0f, 2.0f / (t - b), 0.0f, 0.0f);
   mProjectionMatrix.setColumn(1, pt);

   pt.set(0.0f, 0.0f, 1.0f, 0.0f);
   mProjectionMatrix.setColumn(2, pt);

   pt.set((l + r) / (l - r), (t + b) / (b - t), 1.0f, 1.0f);
   mProjectionMatrix.setColumn(3, pt);

   MatrixF mTempMatrix(true);
   setViewMatrix(mTempMatrix);
   setWorldMatrix(mTempMatrix);

   // Set the viewport to the clip rect
   RectI viewport(mClip.point.x, mClip.point.y, mClip.extent.x, mClip.extent.y);
   setViewport(viewport);
}

VkPhysicalDevice GFXVulkanDevice::getVKPhysicalDevice()
{
   GFXVulkanCardProfiler* vkCardProfiler = static_cast<GFXVulkanCardProfiler*>(mCardProfiler);
   return vkCardProfiler->mPhysicalDevice;
}

VkQueue GFXVulkanDevice::getVKQueue(GFXVulkanQueueType queueType) {
   switch (queueType)
   {
   case GFX_VULKAN_GRAPHICS_QUEUE:
      return mGraphicsQueue;
   case GFX_VULKAN_PRESENT_QUEUE:
      return mPresentQueue;
   case GFX_VULKAN_COMPUTE_QUEUE:
      return mComputeQueue;
   default:
      AssertWarn(false, "GFXVulkanDevice::getVKQueue() - Queue not specified! Errors with Vulkan may occur.");
      return NULL;
   }
}

GFXVulkanVertexBuffer* GFXVulkanDevice::findVBPool(const GFXVertexFormat* vertexFormat, U32 numVertsNeeded)
{
   PROFILE_SCOPE(GFXVulkanDevice_findVBPool);

   for (U32 i = 0; i < mVolatileVBList.size(); i++)
      if (mVolatileVBList[i]->mVertexFormat.isEqual(*vertexFormat))
         return mVolatileVBList[i];

   return NULL;
}

GFXVulkanVertexBuffer* GFXVulkanDevice::createVBPool(const GFXVertexFormat* vertexFormat, U32 vertSize)
{
   PROFILE_SCOPE(GFXVulkanDevice_createVBPool);

   // this is a bit funky, but it will avoid problems with (lack of) copy constructors
   //    with a push_back() situation
   mVolatileVBList.increment();
   StrongRefPtr<GFXVulkanVertexBuffer> newBuff;
   newBuff = new GFXVulkanVertexBuffer(GFX, 0, vertexFormat, vertSize, GFXBufferTypeVolatile);

   newBuff->mNumVerts = 0;
   newBuff->mBufferType = GFXBufferTypeVolatile;
   newBuff->mVertexFormat.copy(*vertexFormat);
   newBuff->mVertexSize = vertSize;
   newBuff->mDevice = this;

   // Requesting it will allocate it.
   vertexFormat->getDecl();

   VkDeviceSize byteWidth = vertSize * GFX_MAX_DYNAMIC_VERTS;

   VkBufferCreateInfo bufferCI{};
   bufferCI.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bufferCI.size = byteWidth;
   bufferCI.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

   VmaAllocationCreateInfo vBufferAllocCI{};
   vBufferAllocCI.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   vBufferAllocCI.usage = VMA_MEMORY_USAGE_AUTO;

   AssertFatal(vmaCreateBuffer(GFXVK->getVKAllocator(), &bufferCI, &vBufferAllocCI, &newBuff->mVKVolatileBuffer.buffer, &newBuff->mVKVolatileBuffer.allocation, &newBuff->mVKVolatileBuffer.allocInfo) == VK_SUCCESS,
      "GFXVulkanDevice::createVBPool() - Failed to allocate a dynamic vertex buffer!");
   vmaSetAllocationName(GFXVK->getVKAllocator(), newBuff->mVKVolatileBuffer.allocation, String::ToString("Vertex buffer %x (created for pool)", newBuff->mVKVolatileBuffer).c_str());
   vmaGetAllocationInfo(GFXVK->getVKAllocator(), newBuff->mVKVolatileBuffer.allocation, &newBuff->mVKVolatileBuffer.allocInfo);
   //Con::printf("Created vertex buffer: %s", newBuff->mVKVolatileBuffer.allocInfo.pName);
   mVolatileVBList.last() = newBuff;

   return newBuff;
}

bool GFXVulkanDevice::_handleGFXEvent(GFXDevice::GFXDeviceEventType event)
{
   switch (event)
   {
   case GFXDevice::deInit:
      break;

   case GFXDevice::deDestroy:
      for(U32 i = 0; i < mShaders.size();)
      {
         bool isGeneric;
         for (U32 j = 0; j < GS_COUNT; j++)
         {
            isGeneric = std::find(mShaders.begin(), mShaders.end(), mGenericShader[j]) != mShaders.end();
         }
         bool isManaged = false;
         if (mDrawer)
         {
            GFXDrawUtil* drawUtil = GFX->getDrawUtil();
            isManaged = drawUtil->managesShader(mShaders[i]);
         }
         if (!isGeneric && !isManaged)
         {
            if (static_cast<GFXVulkanShader*>(mShaders[i])->getGraphicsPipeline() != nullptr && mShaders[i]->getPixVersion() >= 0.0)
            {
               vkDestroyPipeline(GFXVK->getVKLogicalDevice(), static_cast<GFXVulkanShader*>(mShaders[i])->getGraphicsPipeline(), nullptr);
               vkDestroyPipelineLayout(GFXVK->getVKLogicalDevice(), static_cast<GFXVulkanShader*>(mShaders[i])->getPipelineLayout(), nullptr);
               mShaders[i]->zombify();
            }
            mShaders.erase(std::next(mShaders.begin(), i));
         }
         else
         {
            i++;
         }
      }
      while (!mStateBlocks.empty())
      {
         dynamic_cast<GFXVulkanStateBlock*>(mStateBlocks[0])->zombify();
         mStateBlocks.erase(mStateBlocks.begin());
      }
      break;

   case GFXDevice::deStartOfFrame:
      break;

   default:
      break;
   }

   return true;
}


inline void GFXVulkanDevice::preDrawPrimitive()
{
   if (mStateDirty)
   {
      updateStates();
   }

   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   AssertFatal(mCurrVertexDecl, "");
   const GFXVulkanVertexDecl* decl = static_cast<const GFXVulkanVertexDecl*>(mCurrVertexDecl);

   for (int i = 0; i < 2; ++i)
   {
      if (mCurrentVertexBuffer[i])
      {
         mCurrentVertexBuffer[i]->prepare();
         decl->prepareVertexFormat(); // old vertex buffer/format
      }
      if (mCurrentPrimitiveBuffer)
      {
         mCurrentPrimitiveBuffer->prepare();
      }
   }
}

inline void GFXVulkanDevice::postDrawPrimitive(U32 primitiveCount)
{
   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

U32 GFXVulkanDevice::primCountToIndexCount(GFXPrimitiveType primType, U32 primitiveCount)
{
   switch (primType)
   {
   case GFXPointList:
      return primitiveCount;
      break;
   case GFXLineList:
      return primitiveCount * 2;
      break;
   case GFXLineStrip:
      return primitiveCount + 1;
      break;
   case GFXTriangleList:
      return primitiveCount * 3;
      break;
   case GFXTriangleStrip:
      return 2 + primitiveCount;
      break;
   default:
      AssertFatal(false, "GFXGLDevice::primCountToIndexCount - unrecognized prim type");
      break;

   }
   return 0;
}

void GFXVulkanDevice::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   preDrawPrimitive();
   if (mPipelineInterface.mInputAssemblyState->topology != GFXVulkanPrimType[primType])
   {
      mPipelineInterface.mInputAssemblyState->topology = GFXVulkanPrimType[primType];
      vkDestroyPipeline(GFXVK->getVKLogicalDevice(), dynamic_cast<GFXVulkanShader*>(mCurrentShader)->getGraphicsPipeline(), nullptr);
      mPipelineInterface.generatePipeline(dynamic_cast<GFXVulkanShader*>(mCurrentShader)->getGraphicsPipeline(), dynamic_cast<GFXVulkanShader*>(mCurrentShader)->getPipelineLayout());
   }
   dynamic_cast<GFXVulkanShader*>(mCurrentShader)->useProgram();

   if (mVolatileVBList[0])
      vertexStart += mVolatileVBList[0]->mVolatileStart;

   vkCmdDraw(GFXVK->getVKActiveCommandBuffer(), primCountToIndexCount(primType, primitiveCount), 1, vertexStart, 0);

   /*if (mDrawInstancesCount)
      glDrawArraysInstanced(GFXGLPrimType[primType], vertexStart, primCountToIndexCount(primType, primitiveCount), mDrawInstancesCount);
   else
      glDrawArrays(GFXGLPrimType[primType], vertexStart, primCountToIndexCount(primType, primitiveCount));*/

   postDrawPrimitive(primitiveCount);
}

void GFXVulkanDevice::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts, U32 startIndex, U32 primitiveCount)
{
   preDrawPrimitive();

   AssertFatal(mCurrentPB != NULL, "Trying to call drawIndexedPrimitive with no current index buffer, call _setPrimitiveBuffer()");

   if (mPipelineInterface.mInputAssemblyState->topology != GFXVulkanPrimType[primType])
   {
      mPipelineInterface.mInputAssemblyState->topology = GFXVulkanPrimType[primType];
      mCurrentShader->zombify();
      mCurrentShader->resurrect();
   }
   dynamic_cast<GFXVulkanShader*>(mCurrentShader)->useProgram();

   if (mVolatileVBList[0])
      startVertex += mVolatileVBList[0]->mVolatileStart;

   vkCmdDrawIndexed(GFXVK->getVKActiveCommandBuffer(), primCountToIndexCount(primType, primitiveCount), 1, mCurrentPB->mVolatileStart + startIndex, startVertex, 0);

   /*if (mDrawInstancesCount)
      glDrawArraysInstanced(GFXGLPrimType[primType], vertexStart, primCountToIndexCount(primType, primitiveCount), mDrawInstancesCount);
   else
      glDrawArrays(GFXGLPrimType[primType], vertexStart, primCountToIndexCount(primType, primitiveCount));*/

   postDrawPrimitive(primitiveCount);
}

//
// Register this device with GFXInit
//
class GFXVulkanRegisterDevice
{
public:
   GFXVulkanRegisterDevice()
   {
      GFXInit::getRegisterDeviceSignal().notify(&GFXVulkanDevice::enumerateAdapters);
   }
};

static GFXVulkanRegisterDevice pNullRegisterDevice;
