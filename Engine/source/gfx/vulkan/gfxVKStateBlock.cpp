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

#include "gfx/vulkan/gfxVKStateBlock.h"
#include "gfx/vulkan/gfxVKDevice.h"
#include "gfx/vulkan/gfxVKWindowTarget.h"
#include "core/crc.h"

namespace DictHash
{
   inline U32 hash(const GFXSamplerStateDesc& data)
   {
      return CRC::calculateCRC(&data, sizeof(GFXSamplerStateDesc));;
   }
}

GFXVulkanStateBlock::GFXVulkanStateBlock(const GFXStateBlockDesc& desc) :
   mDesc(desc),
   mCachedHashValue(desc.getHashValue())
{
   AssertFatal(GFXVK->getVKInstance(), "GFXVulkanStateBlock - Instance invalid!");
   AssertFatal(GFXVK->getVKPhysicalDevice(), "GFXVulkanStateBlock - Physical device invalid!");
   AssertFatal(GFXVK->getVKLogicalDevice(), "GFXVulkanStateBlock - Logical device invalid!");

   mDynamicStates.push_back(VK_DYNAMIC_STATE_VIEWPORT);
   mDynamicStates.push_back(VK_DYNAMIC_STATE_SCISSOR);
   if (mDesc.stencilEnable) {
      mDynamicStates.push_back(VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE);
   }
   mDynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
   mDynamicState.dynamicStateCount = mDynamicStates.size();
   mDynamicState.pDynamicStates = mDynamicStates.address();

   mInputAssemblyState.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
   mInputAssemblyState.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
   mInputAssemblyState.primitiveRestartEnable = VK_FALSE;

   VkViewport viewport{};
   VkRect2D scissor{};
   viewport.x = GFXVK->getViewport().point.x;
   viewport.y = GFXVK->getViewport().point.y;
   viewport.width = (F32)GFXVK->getViewport().extent.x;
   viewport.height = (F32)GFXVK->getViewport().extent.y;
   viewport.minDepth = 0.0f;
   viewport.maxDepth = 1.0f;
   scissor.offset = { 0, 0 };
   scissor.extent.width = (F32)GFXVK->getViewport().extent.x;
   scissor.extent.height = (F32)GFXVK->getViewport().extent.y;
   mViewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
   mViewportState.viewportCount = 1;
   mViewportState.pViewports = &viewport;
   mViewportState.scissorCount = 1; // Torque3D doesn't use scissors. Unsure if that's a planned feature or not.
   mViewportState.pScissors = &scissor;

   mRasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
   mRasterizer.depthClampEnable = VK_FALSE; // TODO: Figure out whether shadow rendering needs this enabled!
   mRasterizer.rasterizerDiscardEnable = VK_FALSE;
   mRasterizer.polygonMode = GFXVulkanFillMode[mDesc.fillMode];
   mRasterizer.lineWidth = 1.0f;
   mRasterizer.cullMode = GFXVulkanCullMode[mDesc.cullMode];
   mRasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE; // FIXME: Hardcoded for now, see if this is defined in the state block!
   mRasterizer.depthBiasEnable = mDesc.zBias != 0.0f;
   mRasterizer.depthBiasConstantFactor = mDesc.zBias;
   mRasterizer.depthBiasSlopeFactor = mDesc.zSlopeBias;

   mMultisampleState.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
   mMultisampleState.sampleShadingEnable = VK_FALSE; // TODO: Implement later!
   mMultisampleState.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

   mColorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

   mColorBlendState.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
   mColorBlendState.logicOpEnable = VK_FALSE;
   mColorBlendState.attachmentCount = 1;
   mColorBlendState.pAttachments = &mColorBlendAttachment;

   mDepthStencilState.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
   mDepthStencilState.depthTestEnable = VK_TRUE;
   mDepthStencilState.depthWriteEnable = VK_TRUE;
   mDepthStencilState.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

   GFXVK->getVKPipelineInterface().mDynamicState = &mDynamicState;
   GFXVK->getVKPipelineInterface().mViewportState = &mViewportState;
   GFXVK->getVKPipelineInterface().mInputAssemblyState = &mInputAssemblyState;
   GFXVK->getVKPipelineInterface().mRasterizer = &mRasterizer;
   GFXVK->getVKPipelineInterface().mMultisampleState = &mMultisampleState;
   GFXVK->getVKPipelineInterface().mColorBlendAttachment = &mColorBlendAttachment;
   GFXVK->getVKPipelineInterface().mColorBlendState = &mColorBlendState;
   GFXVK->getVKPipelineInterface().mDepthStencilState = &mDepthStencilState;

   static Map<GFXSamplerStateDesc, VkSampler> mSamplersMap;

   for (int i = 0; i < GFX_TEXTURE_STAGE_COUNT; ++i)
   {
      GFXSamplerStateDesc& ssd = mDesc.samplers[i];
      Map<GFXSamplerStateDesc, VkSampler>::Iterator itr = mSamplersMap.find(ssd);
      if (itr == mSamplersMap.end())
      {
         VkSamplerCreateInfo samplerCreate{};
         samplerCreate.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
         samplerCreate.magFilter = minificationFilter(ssd.minFilter);
         samplerCreate.magFilter = GFXVulkanTextureFilter[ssd.magFilter];
         samplerCreate.mipmapMode = mipmappingFilter(ssd.minFilter, ssd.mipFilter, 1);
         samplerCreate.addressModeU = GFXVulkanTextureAddress[ssd.addressModeU];
         samplerCreate.addressModeV = GFXVulkanTextureAddress[ssd.addressModeV];
         samplerCreate.addressModeW = GFXVulkanTextureAddress[ssd.addressModeW];

         if (ssd.addressModeU == GFXAddressBorder ||
            ssd.addressModeV == GFXAddressBorder ||
            ssd.addressModeW == GFXAddressBorder)
         {
            LinearColorF bc = LinearColorF(ssd.borderColor);
            VkBorderColor color = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;

            VkSamplerCustomBorderColorCreateInfoEXT customBorderCreate{};
            customBorderCreate.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT;
            customBorderCreate.customBorderColor.float32[0] = bc.red;
            customBorderCreate.customBorderColor.float32[1] = bc.green;
            customBorderCreate.customBorderColor.float32[2] = bc.blue;
            customBorderCreate.customBorderColor.float32[3] = bc.alpha;
            samplerCreate.pNext = &customBorderCreate;
            samplerCreate.borderColor = color;
         }

         //compare modes
         const bool comparison = ssd.samplerFunc != GFXCmpNever;
         samplerCreate.compareEnable = comparison;
         samplerCreate.compareOp = GFXVulkanCmpFunc[ssd.samplerFunc];
         //glSamplerParameteri(id, GL_TEXTURE_COMPARE_MODE, comparison ? GL_COMPARE_R_TO_TEXTURE_ARB : GL_NONE);
         GFXVulkanCardProfiler* vkCardProfiler = static_cast<GFXVulkanCardProfiler*>(GFXVK->getCardProfiler());
         
         if (vkCardProfiler->getDeviceFeatures().features.samplerAnisotropy)
         {
            samplerCreate.anisotropyEnable = true;
            samplerCreate.maxAnisotropy = ssd.maxAnisotropy;
         }
         AssertFatal(vkCreateSampler(GFXVK->getVKLogicalDevice(), &samplerCreate, nullptr, &mSamplerObjects[i]) == VK_SUCCESS, 
            "GFXVulkanStateBlock - Failed to create sampler!");

         mSamplersMap[ssd] = mSamplerObjects[i];
      }
      else
         mSamplerObjects[i] = itr->value;
   }
}

GFXVulkanStateBlock::~GFXVulkanStateBlock()
{
   static Map<GFXSamplerStateDesc, VkSampler> mSamplersMap;

   for (int i = 0; i < GFX_TEXTURE_STAGE_COUNT; ++i)
   {
      GFXSamplerStateDesc& ssd = mDesc.samplers[i];
      Map<GFXSamplerStateDesc, VkSampler>::Iterator itr = mSamplersMap.find(ssd);
      if (itr == mSamplersMap.end() && GFX)
      {
         vkDestroySampler(GFXVK->getVKLogicalDevice(), mSamplerObjects[i], nullptr);
      }
      if (mSamplerObjects[i])
      {
         mSamplerObjects[i] = NULL;
      }
   }
}

void GFXVulkanStateBlock::activate(GFXVulkanStateBlock* oldState)
{
   bool anythingChanged = false;
#define STATE_CHANGE(state) (!oldState || oldState->mDesc.state != mDesc.state)
#define TOGGLE_STATE(state, value) if(mDesc.state) { anythingChanged = value; value = true; } else { anythingChanged = !value; value = false; }
#define CHECK_TOGGLE_STATE(state, value) if(!oldState || oldState->mDesc.state != mDesc.state) { if(mDesc.state) { anythingChanged = value; value = true; } else { anythingChanged = !value; value = false; }}

   // Blending
   CHECK_TOGGLE_STATE(blendEnable, mColorBlendAttachment.blendEnable);
   if (STATE_CHANGE(blendSrc) || STATE_CHANGE(blendDest))
   {
      mColorBlendAttachment.srcColorBlendFactor = GFXVulkanBlend[mDesc.blendSrc];
      mColorBlendAttachment.srcAlphaBlendFactor = GFXVulkanBlend[mDesc.blendSrc];
      mColorBlendAttachment.dstColorBlendFactor = GFXVulkanBlend[mDesc.blendDest];
      mColorBlendAttachment.dstAlphaBlendFactor = GFXVulkanBlend[mDesc.blendDest];
      anythingChanged = true;
   }
   if (STATE_CHANGE(blendOp))
   {
      mColorBlendAttachment.colorBlendOp = GFXVulkanBlendOp[mDesc.blendOp];
      mColorBlendAttachment.alphaBlendOp = GFXVulkanBlendOp[mDesc.blendOp];
      anythingChanged = true;
   }

   if (mDesc.separateAlphaBlendEnable == true)
   {
      if (STATE_CHANGE(separateAlphaBlendSrc) || STATE_CHANGE(separateAlphaBlendDest))
      {
         mColorBlendAttachment.srcColorBlendFactor = GFXVulkanBlend[mDesc.blendSrc];
         mColorBlendAttachment.srcAlphaBlendFactor = GFXVulkanBlend[mDesc.separateAlphaBlendSrc];
         mColorBlendAttachment.dstColorBlendFactor = GFXVulkanBlend[mDesc.blendDest];
         mColorBlendAttachment.dstAlphaBlendFactor = GFXVulkanBlend[mDesc.separateAlphaBlendDest];
         anythingChanged = true;
      }
      if (STATE_CHANGE(separateAlphaBlendOp))
      {
         mColorBlendAttachment.colorBlendOp = GFXVulkanBlendOp[mDesc.blendOp];
         mColorBlendAttachment.alphaBlendOp = GFXVulkanBlendOp[mDesc.separateAlphaBlendOp];
         anythingChanged = true;
      }
   }

   // Color write masks
   if (STATE_CHANGE(colorWriteRed) || STATE_CHANGE(colorWriteBlue) || STATE_CHANGE(colorWriteGreen) || STATE_CHANGE(colorWriteAlpha))
   {
      mColorBlendAttachment.colorWriteMask = 0;
      if (mDesc.colorWriteRed)
         mColorBlendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
      if (mDesc.colorWriteGreen)
         mColorBlendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
      if (mDesc.colorWriteBlue)
         mColorBlendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
      if (mDesc.colorWriteAlpha)
         mColorBlendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
      anythingChanged = true;
   }

   mColorBlendState.logicOpEnable = VK_FALSE;
   mColorBlendState.attachmentCount = 1;
   mColorBlendState.pAttachments = &mColorBlendAttachment;

   if (STATE_CHANGE(cullMode))
   {
      bool cull = true;
      TOGGLE_STATE(cullMode, cull);
      mRasterizer.cullMode = cull ? GFXVulkanCullMode[mDesc.cullMode] : VK_CULL_MODE_NONE;
      anythingChanged = true;
   }

   CHECK_TOGGLE_STATE(zEnable, mDepthStencilState.depthTestEnable);

   if (STATE_CHANGE(zFunc))
   {
      mDepthStencilState.depthCompareOp = GFXVulkanCmpFunc[mDesc.zFunc];
      anythingChanged = true;
   }

   if (STATE_CHANGE(zBias))
   {
      if (mDesc.zBias == 0)
      {
         mRasterizer.depthBiasEnable = VK_FALSE;
      }
      else
      {
         const F32 depthMul = F32((1 << 24) - 1); // TODO: Try and get this to not assume 24-bit depth! Base it off the current window target's depth texture, maybe...?
         mRasterizer.depthBiasEnable = VK_FALSE;
         mRasterizer.depthBiasConstantFactor = mDesc.zSlopeBias;
         mRasterizer.depthBiasSlopeFactor = mDesc.zBias * depthMul;
      }
      anythingChanged = true;
   }

   if (STATE_CHANGE(zWriteEnable))
   {
      mDepthStencilState.depthWriteEnable = (VkBool32)mDesc.zWriteEnable;
      anythingChanged = true;
   }

   CHECK_TOGGLE_STATE(stencilEnable, mDepthStencilState.stencilTestEnable);
   if (STATE_CHANGE(stencilFunc) || STATE_CHANGE(stencilRef) || STATE_CHANGE(stencilMask))
   {
      mDepthStencilState.front.compareOp = GFXVulkanCmpFunc[mDesc.stencilFunc];
      mDepthStencilState.front.reference = mDesc.stencilRef;
      mDepthStencilState.front.compareMask = mDesc.stencilMask;
      mDepthStencilState.back.compareOp = GFXVulkanCmpFunc[mDesc.stencilFunc];
      mDepthStencilState.back.reference = mDesc.stencilRef;
      mDepthStencilState.back.compareMask = mDesc.stencilMask;
      anythingChanged = true;
   }
   if (STATE_CHANGE(stencilFailOp) || STATE_CHANGE(stencilZFailOp) || STATE_CHANGE(stencilPassOp))
   {
      mDepthStencilState.front.failOp = GFXVulkanStencilOp[mDesc.stencilFailOp];
      mDepthStencilState.front.depthFailOp = GFXVulkanStencilOp[mDesc.stencilZFailOp];
      mDepthStencilState.front.passOp = GFXVulkanStencilOp[mDesc.stencilPassOp];
      mDepthStencilState.back.failOp = GFXVulkanStencilOp[mDesc.stencilFailOp];
      mDepthStencilState.back.depthFailOp = GFXVulkanStencilOp[mDesc.stencilZFailOp];
      mDepthStencilState.back.passOp = GFXVulkanStencilOp[mDesc.stencilPassOp];
      anythingChanged = true;
   }
   if (STATE_CHANGE(stencilWriteMask))
   {
      mDepthStencilState.front.writeMask = mDesc.stencilWriteMask;
      mDepthStencilState.back.writeMask = mDesc.stencilWriteMask;
      anythingChanged = true;
   }
   if (STATE_CHANGE(fillMode))
   {
      mRasterizer.polygonMode = GFXVulkanFillMode[mDesc.fillMode];
      anythingChanged = true;
   }

   GFXVK->getVKPipelineInterface().mViewportState = &mViewportState;
   GFXVK->getVKPipelineInterface().mInputAssemblyState = &mInputAssemblyState;
   GFXVK->getVKPipelineInterface().mRasterizer = &mRasterizer;
   GFXVK->getVKPipelineInterface().mMultisampleState = &mMultisampleState;
   GFXVK->getVKPipelineInterface().mColorBlendAttachment = &mColorBlendAttachment;
   GFXVK->getVKPipelineInterface().mColorBlendState = &mColorBlendState;
   GFXVK->getVKPipelineInterface().mDepthStencilState = &mDepthStencilState;
   if (dynamic_cast<GFXVulkanShader*>(GFXVK->mCurrentShader)->getGraphicsPipeline() != nullptr && anythingChanged)
   {
      vkDestroyPipeline(GFXVK->getVKLogicalDevice(), dynamic_cast<GFXVulkanShader*>(GFXVK->mCurrentShader)->getGraphicsPipeline(), nullptr);
      GFXVK->getVKPipelineInterface().generatePipeline(dynamic_cast<GFXVulkanShader*>(GFXVK->mCurrentShader)->getGraphicsPipeline(), dynamic_cast<GFXVulkanShader*>(GFXVK->mCurrentShader)->getPipelineLayout());
   }
#undef CHECK_TOGGLE_STATE
#undef TOGGLE_STATE
#undef STATE_CHANGE
}

U32 GFXVulkanStateBlock::getHashValue() const
{
   return mCachedHashValue;
}

const GFXStateBlockDesc& GFXVulkanStateBlock::getDesc() const
{
   return mDesc;
}

void GFXVulkanStateBlock::zombify()
{
   static Map<GFXSamplerStateDesc, VkSampler> mSamplersMap;

   for (int i = 0; i < GFX_TEXTURE_STAGE_COUNT; ++i)
   {
      GFXSamplerStateDesc& ssd = mDesc.samplers[i];
      Map<GFXSamplerStateDesc, VkSampler>::Iterator itr = mSamplersMap.find(ssd);
      if (itr == mSamplersMap.end() && GFXVK->getVKLogicalDevice() != nullptr)
      {
         vkDestroySampler(GFXVK->getVKLogicalDevice(), mSamplerObjects[i], nullptr);
      }
      if (mSamplerObjects[i])
      {
         mSamplerObjects[i] = NULL;
      }
   }
}

void GFXVulkanStateBlock::resurrect()
{
   static Map<GFXSamplerStateDesc, VkSampler> mSamplersMap;

   for (int i = 0; i < GFX_TEXTURE_STAGE_COUNT; ++i)
   {
      GFXSamplerStateDesc& ssd = mDesc.samplers[i];
      Map<GFXSamplerStateDesc, VkSampler>::Iterator itr = mSamplersMap.find(ssd);
      if (itr == mSamplersMap.end())
      {
         VkSamplerCreateInfo samplerCreate{};
         samplerCreate.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
         samplerCreate.magFilter = minificationFilter(ssd.minFilter);
         samplerCreate.magFilter = GFXVulkanTextureFilter[ssd.magFilter];
         samplerCreate.mipmapMode = mipmappingFilter(ssd.minFilter, ssd.mipFilter, 1);
         samplerCreate.addressModeU = GFXVulkanTextureAddress[ssd.addressModeU];
         samplerCreate.addressModeV = GFXVulkanTextureAddress[ssd.addressModeV];
         samplerCreate.addressModeW = GFXVulkanTextureAddress[ssd.addressModeW];

         if (ssd.addressModeU == GFXAddressBorder ||
            ssd.addressModeV == GFXAddressBorder ||
            ssd.addressModeW == GFXAddressBorder)
         {
            LinearColorF bc = LinearColorF(ssd.borderColor);
            VkBorderColor color = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;

            VkSamplerCustomBorderColorCreateInfoEXT customBorderCreate{};
            customBorderCreate.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT;
            customBorderCreate.customBorderColor.float32[0] = bc.red;
            customBorderCreate.customBorderColor.float32[1] = bc.green;
            customBorderCreate.customBorderColor.float32[2] = bc.blue;
            customBorderCreate.customBorderColor.float32[3] = bc.alpha;
            samplerCreate.pNext = &customBorderCreate;
            samplerCreate.borderColor = color;
         }

         //compare modes
         const bool comparison = ssd.samplerFunc != GFXCmpNever;
         samplerCreate.compareEnable = comparison;
         samplerCreate.compareOp = GFXVulkanCmpFunc[ssd.samplerFunc];
         //glSamplerParameteri(id, GL_TEXTURE_COMPARE_MODE, comparison ? GL_COMPARE_R_TO_TEXTURE_ARB : GL_NONE);
         GFXVulkanCardProfiler* vkCardProfiler = static_cast<GFXVulkanCardProfiler*>(GFXVK->getCardProfiler());

         if (vkCardProfiler->getDeviceFeatures().features.samplerAnisotropy)
         {
            samplerCreate.anisotropyEnable = true;
            samplerCreate.maxAnisotropy = ssd.maxAnisotropy;
         }
         AssertFatal(vkCreateSampler(GFXVK->getVKLogicalDevice(), &samplerCreate, nullptr, &mSamplerObjects[i]) == VK_SUCCESS,
            "GFXVulkanStateBlock - Failed to create sampler!");

         mSamplersMap[ssd] = mSamplerObjects[i];
      }
      else
         mSamplerObjects[i] = itr->value;
   }
}
