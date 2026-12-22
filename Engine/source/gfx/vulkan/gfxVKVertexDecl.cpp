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

//-----------------------------------------------------------------------------

#include "gfx/vulkan/gfxVKDevice.h"
#include "gfx/vulkan/gfxVKHelpers.h"
#include "gfx/vulkan/gfxVKVertexDecl.h"

void GFXVulkanVertexDecl::init(const GFXVertexFormat *format)
{
   AssertFatal(!mFormat, "");
   mFormat = format;
  
   for(int i = 0; i < 2; ++i)
      _initVerticesFormat(i);   
}

void GFXVulkanVertexDecl::prepareVertexFormat() const
{
   AssertFatal(mFormat, "GFXVulkanVertexDecl::prepareVertexFormat - Vertex format not initialized!");

   std::array<VkVertexInputAttributeDescription, Torque::VK_VertexAttrib_COUNT> attributeDescriptions{};
   for (U32 i = 0; i < mVKVerticesFormat.size(); i++)
   {
      const TVkVertexAttribData& vkElement = mVKVerticesFormat[i];

      VkVertexInputAttributeDescription attrDesc{};
      attrDesc.binding = vkElement.stream;
      attrDesc.location = vkElement.attrIndex;
      attrDesc.offset = vkElement.pointerFirst;
      attrDesc.format = vkElement.format;
      //glVertexAttribFormat(glElement.attrIndex, glElement.elementCount, glElement.type, glElement.normalized, (uintptr_t)glElement.pointerFirst);
      //glVertexAttribBinding(glElement.attrIndex, glElement.stream);

      if (vkElement.format != VK_FORMAT_UNDEFINED)
      {
         attributeDescriptions[vkElement.attrIndex] = attrDesc;
      }
   }

   updateActiveVertexAttrib(attributeDescriptions);

   return;
}

void GFXVulkanVertexDecl::prepareBuffer_old(U32 stream, S32 mBuffer, S32 mDivisor) const
{
   PROFILE_SCOPE(GFXVulkanVertexDecl_prepare);
   AssertFatal(mFormat, "GFXVulkanVertexDecl::prepareBuffer_old - Not inited");

   /*if( GFXGL->mCapabilities.vertexAttributeBinding )
      return;*/   

   // Bind the buffer...
   //glBindBuffer(GL_ARRAY_BUFFER, mBuffer);
   //GFXGL->getOpenglCache()->setCacheBinded(GL_ARRAY_BUFFER, mBuffer);

   // Loop thru the vertex format elements adding the array state...   
   for ( U32 i=0; i < mVKVerticesFormat.size(); i++ )
   {
      // glEnableVertexAttribArray are called and cache in GFXGLDevice::preDrawPrimitive

      const TVkVertexAttribData &e = mVKVerticesFormat[i];
      if(e.stream != stream)
         continue;
      
      /*glVertexAttribPointer(
         e.attrIndex,      // attribute
         e.elementCount,   // number of elements per vertex, here (r,g,b)
         e.type,           // the type of each element
         e.normalized,     // take our values as-is
         e.stride,         // stride between each position
         e.pointerFirst    // offset of first element
      );*/
      //glVertexAttribDivisor( e.attrIndex, mDivisor );
   }
}

void GFXVulkanVertexDecl::updateActiveVertexAttrib(std::array<VkVertexInputAttributeDescription, Torque::VK_VertexAttrib_COUNT> attrs) const
{
   AssertFatal(mVertexAttribActiveMask, "GFXVulkanVertexDecl::updateActiveVertexAttrib - No vertex attributes are active!");
   VkVertexInputBindingDescription* VKVertexBinding = new VkVertexInputBindingDescription{};
   VKVertexBinding->binding = 0;
   VKVertexBinding->stride = mStride;
   VKVertexBinding->inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

   VkPipelineVertexInputStateCreateInfo* vertexInputState = new VkPipelineVertexInputStateCreateInfo{};
   vertexInputState->sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
   vertexInputState->vertexBindingDescriptionCount = 1;
   vertexInputState->pVertexBindingDescriptions = VKVertexBinding;
   std::vector<VkVertexInputAttributeDescription> allAttrs = GFXVK->getVKPipelineInterface().mAtttributeDescriptions;
   for (S32 i = 0; i < attrs.size(); i++)
   {
      if (attrs[i].format != VK_FORMAT_UNDEFINED)
      {
         bool containsAttribute = false;
         for (S32 j = 0; j < allAttrs.size(); j++)
         {
            containsAttribute = allAttrs[j].location == attrs[i].location ? true : containsAttribute;
         }
         if (!containsAttribute)
         {
            allAttrs.push_back(attrs[i]);
         }
      }
   }
   GFXVK->getVKPipelineInterface().mAtttributeDescriptions = allAttrs;
   vertexInputState->vertexAttributeDescriptionCount = allAttrs.size();
   vertexInputState->pVertexAttributeDescriptions = GFXVK->getVKPipelineInterface().mAtttributeDescriptions.data();

   GFXVK->getVKPipelineInterface().mActiveVertexInputState = vertexInputState;


   //U32 lastActiveVerxtexAttrib = GFXGL->getOpenglCache()->getCacheVertexAttribActive();
   //if(mVertexAttribActiveMask == lastActiveVerxtexAttrib)
   //   return;

   //U32 forActiveMask = mVertexAttribActiveMask & ~lastActiveVerxtexAttrib;
   //U32 forDeactiveMask = ~mVertexAttribActiveMask & lastActiveVerxtexAttrib;
   /*for (int i = 0; i < Torque::VK_VertexAttrib_COUNT; ++i)
   {         
      if( BIT(i) & forActiveMask ) //if is active but not in last mask
         //glEnableVertexAttribArray(i);
      else if( BIT(i) & forDeactiveMask ) // if not active but in last mask
         //glDisableVertexAttribArray(i);
   }*/

   //GFXGL->getOpenglCache()->setCacheVertexAttribActive(mVertexAttribActiveMask);
}

void GFXVulkanVertexDecl::_initVerticesFormat2()
{
   for (U32 i = 0; i < 2; ++i)
   {
      _initVerticesFormat(i);
   }
   prepareVertexFormat();
}

void GFXVulkanVertexDecl::_initVerticesFormat(U32 stream)
{   
   U32 buffer = 0;
   mStride = 0;
   for ( U32 i=0; i < mFormat->getElementCount(); i++ )
   {
      const GFXVertexElement &element = mFormat->getElement( i );

      if(element.getStreamIndex() != stream)
         continue;

      AssertFatal(!mFormat->hasBlendIndices() || !element.isSemantic(GFXSemantic::TEXCOORD) || (mFormat->hasBlendIndices() && element.isSemantic(GFXSemantic::TEXCOORD) && element.getSemanticIndex() < 2), 
         "GFXVulkanVertexDecl::_initVerticesFormat - Using blending with more than 2 used texcoords!");

      mStride += element.getSizeInBytes();
   }

   // Loop thru the vertex format elements adding the array state...
   U32 texCoordIndex = 0;
   for ( U32 i=0; i < mFormat->getElementCount(); i++ )
   {
      const GFXVertexElement &element = mFormat->getElement( i );

      if(element.getStreamIndex() != stream)
         continue;

      TVkVertexAttribData vkElement{};
      vkElement.stream = element.getStreamIndex();

      if ( element.isSemantic( GFXSemantic::POSITION ) )
      {           
         vkElement.attrIndex = Torque::VK_VertexAttrib_Position;
         vkElement.elementCount = element.getSizeInBytes() / 4;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32A32_SFLOAT;
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::NORMAL ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_Normal;
         vkElement.elementCount = 3;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32_SFLOAT;
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::TANGENT ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_Tangent;
         vkElement.elementCount = 3;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32_SFLOAT;
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::TANGENTW ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_TangentW;
         vkElement.elementCount = element.getSizeInBytes()/4;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32_SFLOAT;
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::BINORMAL ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_Binormal;
         vkElement.elementCount = 3;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32_SFLOAT; //GL_FLOAT
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::COLOR ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_Color;
         vkElement.elementCount = element.getSizeInBytes();
         vkElement.normalized = true;
         vkElement.format = VK_FORMAT_R32G32B32A32_SFLOAT; //GL_FLOAT
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::BLENDWEIGHT ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_BlendWeight0 + element.getSemanticIndex();
         vkElement.elementCount = 4;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32A32_SFLOAT; //GL_FLOAT
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else if ( element.isSemantic( GFXSemantic::BLENDINDICES ) )
      {
         vkElement.attrIndex = Torque::VK_VertexAttrib_BlendIndex0 + element.getSemanticIndex();
         vkElement.elementCount = 4;
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32A32_UINT; //GL_UNSIGNED_BYTE;
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
      }
      else // Everything else is a texture coordinate.
      {
         String name = element.getSemantic();
         vkElement.elementCount = element.getSizeInBytes() / 4;
         texCoordIndex = getMax(texCoordIndex, element.getSemanticIndex());
         vkElement.attrIndex = Torque::VK_VertexAttrib_TexCoord0 + texCoordIndex;
            
         vkElement.normalized = false;
         vkElement.format = VK_FORMAT_R32G32B32A32_SFLOAT; //GL_FLOAT
         vkElement.stride = mStride;
         vkElement.pointerFirst = buffer;

         buffer += element.getSizeInBytes();
         ++texCoordIndex;
      }
      mVKVerticesFormat.push_back(vkElement);

      AssertFatal(!( mVertexAttribActiveMask & BIT(vkElement.attrIndex) ), "GFXVulkanVertexBuffer::_initVerticesFormat - Duplicate vertex attribute index/location detected!");
      mVertexAttribActiveMask |= BIT(vkElement.attrIndex);
   }

   mVertexSize[stream] = mStride;
   AssertFatal(mStride == buffer, "");
}
