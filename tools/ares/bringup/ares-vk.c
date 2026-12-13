// SPDX-License-Identifier: GPL-3.0-or-later
/* Vulkan 1.0, one storage buffer, one direct dispatch, no WSI or extensions.
 * Generate ares-vk-spv.h with glslangValidator -V --vn shader ares-vk.comp -o ares-vk-spv.h.
 * This short-lived diagnostic exits immediately on Vulkan errors. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "ares-vk-spv.h"

#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS) { \
	fprintf(stderr, "%s: VkResult %d\n", #call, r); return 1; } } while (0)

enum { count = 1024, bytes = count * sizeof(uint32_t) };

int main(int argc, char **argv)
{
	int software = argc == 2 && !strcmp(argv[1], "--cpu");
	if (argc != 1 && !software) {
		fprintf(stderr, "usage: %s [--cpu]\n", argv[0]);
		return 2;
	}
	VkInstance instance;
	VkInstanceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	CHECK(vkCreateInstance(&ci, NULL, &instance));
	VkPhysicalDevice devices[16], gpu = VK_NULL_HANDLE;
	uint32_t n = 16;
	CHECK(vkEnumeratePhysicalDevices(instance, &n, devices));
	for (uint32_t i = 0; i < n; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(devices[i], &p);
		printf("%s vendor=%#x device=%#x type=%d\n", p.deviceName, p.vendorID, p.deviceID, p.deviceType);
		/* PanVK packs the Panfrost product and revision into gpu_id. */
		if (software ? p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU :
		    (p.vendorID == 0x13b5 && (p.deviceID >> 16) == 0x9080 &&
		     p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU))
			gpu = devices[i];
	}
	if (!gpu) {
		fprintf(stderr, "No matching %s device\n", software ? "CPU" : "Mali-G77 0x9080");
		return 1;
	}
	VkQueueFamilyProperties families[32];
	n = 32;
	vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
	uint32_t q = 0;
	while (q < n && !(families[q].queueFlags & VK_QUEUE_COMPUTE_BIT)) q++;
	if (q == n) { fprintf(stderr, "No compute queue\n"); return 1; }
	float priority = 1;
	VkDeviceQueueCreateInfo queue_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = q, .queueCount = 1, .pQueuePriorities = &priority };
	VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info };
	VkDevice dev;
	CHECK(vkCreateDevice(gpu, &di, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, q, 0, &queue);
	VkBuffer buffer;
	VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = bytes, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
	CHECK(vkCreateBuffer(dev, &bi, NULL, &buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(dev, buffer, &req);
	VkPhysicalDeviceMemoryProperties mem;
	vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
	uint32_t t = 0;
	for (; t < mem.memoryTypeCount; t++)
		if ((req.memoryTypeBits & (1u << t)) &&
		    (mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) break;
	if (t == mem.memoryTypeCount) { fprintf(stderr, "No mappable SSBO memory\n"); return 1; }
	VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size, .memoryTypeIndex = t };
	VkDeviceMemory memory;
	CHECK(vkAllocateMemory(dev, &ai, NULL, &memory));
	CHECK(vkBindBufferMemory(dev, buffer, memory, 0));
	void *mapped;
	CHECK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
	uint32_t *values = mapped;
	for (uint32_t i = 0; i < count; i++) values[i] = i ^ 0x5a5a5a5au;
	VkMappedMemoryRange range = { .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
		.memory = memory, .size = VK_WHOLE_SIZE };
	CHECK(vkFlushMappedMemoryRanges(dev, 1, &range));
	VkDescriptorSetLayoutBinding binding = { .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		.descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
	VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = 1, .pBindings = &binding };
	VkDescriptorSetLayout layout;
	CHECK(vkCreateDescriptorSetLayout(dev, &li, NULL, &layout));
	VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
	VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size };
	VkDescriptorPool pool;
	CHECK(vkCreateDescriptorPool(dev, &pi, NULL, &pool));
	VkDescriptorSetAllocateInfo si = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &layout };
	VkDescriptorSet set;
	CHECK(vkAllocateDescriptorSets(dev, &si, &set));
	VkDescriptorBufferInfo info = { buffer, 0, bytes };
	VkWriteDescriptorSet write = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = set, .descriptorCount = 1, .descriptorType = size.type, .pBufferInfo = &info };
	vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
	VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1, .pSetLayouts = &layout };
	VkPipelineLayout pl;
	CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
	VkShaderModuleCreateInfo mi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = sizeof(shader), .pCode = shader };
	VkShaderModule module;
	CHECK(vkCreateShaderModule(dev, &mi, NULL, &module));
	VkComputePipelineCreateInfo pipeline_info = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.layout = pl, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		.stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main" } };
	VkPipeline pipeline;
	CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
	VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = q };
	VkCommandPool cp;
	CHECK(vkCreateCommandPool(dev, &cpi, NULL, &cp));
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = cp, .commandBufferCount = 1 };
	VkCommandBuffer cmd;
	CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	CHECK(vkBeginCommandBuffer(cmd, &begin));
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
	vkCmdDispatch(cmd, count / 32, 1, 1);
	VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
		0, 1, &barrier, 0, NULL, 0, NULL);
	CHECK(vkEndCommandBuffer(cmd));
	VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK(vkCreateFence(dev, &fi, NULL, &fence));
	VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
	CHECK(vkQueueSubmit(queue, 1, &submit, fence));
	CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 30000000000ull));
	CHECK(vkInvalidateMappedMemoryRanges(dev, 1, &range));
	for (uint32_t i = 0; i < count; i++) {
		uint32_t expected = (i ^ 0x5a5a5a5au) * 1664525u + 1013904223u + i;
		if (values[i] != expected) {
			fprintf(stderr, "word %u: %#x expected %#x\n", i, values[i], expected);
			return 1;
		}
	}
	vkDestroyFence(dev, fence, NULL);
	vkDestroyCommandPool(dev, cp, NULL);
	vkDestroyPipeline(dev, pipeline, NULL);
	vkDestroyShaderModule(dev, module, NULL);
	vkDestroyPipelineLayout(dev, pl, NULL);
	vkDestroyDescriptorPool(dev, pool, NULL);
	vkDestroyDescriptorSetLayout(dev, layout, NULL);
	vkUnmapMemory(dev, memory);
	vkDestroyBuffer(dev, buffer, NULL);
	vkFreeMemory(dev, memory, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(instance, NULL);
	printf("%s: fence signaled, %d SSBO words matched\n", software ? "CPU" : "G77", count);
	return 0;
}
