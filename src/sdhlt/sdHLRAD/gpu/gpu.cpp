#include "gpu.h"
#include "duty.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "spirv/trace_bsp_spirv.h" // generated: g_trace_bsp_spirv[]
#include "spirv/gather_spirv.h"    // generated: g_gather_spirv[]
// One float-normalize gather kernel per traversal-stack depth. The stack is
// seven per-thread arrays, so the shallowest variant that still covers the
// map's real BSP depth is the one that keeps the most threads resident.
#include "spirv/gather_f32_d16_spirv.h"
#include "spirv/gather_f32_d24_spirv.h"
#include "spirv/gather_f32_d32_spirv.h"
#include "spirv/gather_f32_d48_spirv.h"
#include "spirv/gather_f32_d64_spirv.h"
#include "spirv/gather_f32_d96_spirv.h"
#include "spirv/gather_f32_d128_spirv.h"
#include "spirv/gather_f32_d192_spirv.h"
#include "spirv/gather_f32_s1_d32_spirv.h"
#include "spirv/gather_parallel_spirv.h"
#include "spirv/formfactor_spirv.h" // generated: g_formfactor_spirv[]
#include "spirv/bounce_spirv.h"     // generated: g_bounce_spirv[]
#include "spirv/ao_parallel_spirv.h"
#include "spirv/ao_spirv.h"         // generated: g_ao_spirv[]

// vulkan host plumbing for the gpu lighting backend the loader is opened
// dynamically from the vulkan loader libraries that ship with the gpu
// driver), so building needs only the vendored khronos headers and running
// without a vulkan driver degrades to a clean error string that lets the
// rad stage fall back to the cpu path with a warning

namespace rad
{
    namespace gpu
    {
        namespace
        {
            // the narrow slice of the api we call, resolved at runtime
            struct vk_functions
            {
                PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
                PFN_vkCreateInstance CreateInstance = nullptr;
                PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
                PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
                PFN_vkGetPhysicalDeviceFeatures GetPhysicalDeviceFeatures = nullptr;
                PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
                PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
                PFN_vkCreateDevice CreateDevice = nullptr;
                PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;

                PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
                PFN_vkCreateBuffer CreateBuffer = nullptr;
                PFN_vkDestroyBuffer DestroyBuffer = nullptr;
                PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
                PFN_vkAllocateMemory AllocateMemory = nullptr;
                PFN_vkFreeMemory FreeMemory = nullptr;
                PFN_vkBindBufferMemory BindBufferMemory = nullptr;
                PFN_vkMapMemory MapMemory = nullptr;
                PFN_vkUnmapMemory UnmapMemory = nullptr;
                PFN_vkCreateShaderModule CreateShaderModule = nullptr;
                PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
                PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
                PFN_vkCreateComputePipelines CreateComputePipelines = nullptr;
                PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
                PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
                PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
                PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;
                PFN_vkResetDescriptorPool ResetDescriptorPool = nullptr;
                PFN_vkCreateCommandPool CreateCommandPool = nullptr;
                PFN_vkResetCommandPool ResetCommandPool = nullptr;
                PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;
                PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
                PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
                PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
                PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
                PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
                PFN_vkCmdPushConstants CmdPushConstants = nullptr;
                PFN_vkCmdDispatch CmdDispatch = nullptr;
                PFN_vkCmdCopyBuffer CmdCopyBuffer = nullptr;
                PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
                PFN_vkCreateFence CreateFence = nullptr;
                PFN_vkDestroyFence DestroyFence = nullptr;
                PFN_vkResetFences ResetFences = nullptr;
                PFN_vkWaitForFences WaitForFences = nullptr;
                PFN_vkQueueSubmit QueueSubmit = nullptr;
                PFN_vkCreateQueryPool CreateQueryPool = nullptr;
                PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
                PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
                PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
                PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
            };

            struct device_state
            {
                void *library = nullptr;
                vk_functions fn;
                VkInstance instance = VK_NULL_HANDLE;
                VkPhysicalDevice physical = VK_NULL_HANDLE;
                VkPhysicalDeviceMemoryProperties memory_properties = {};
                uint32_t queue_family = 0;
                uint32_t timestamp_bits = 0;
                float timestamp_period = 0;
                VkDevice device = VK_NULL_HANDLE;
                VkQueue queue = VK_NULL_HANDLE;
                VkCommandPool command_pool = VK_NULL_HANDLE;
                VkCommandBuffer command_buffer = VK_NULL_HANDLE;
                VkFence fence = VK_NULL_HANDLE;
                VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;

                // cached trace pipeline
                VkDescriptorSetLayout trace_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout trace_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline trace_pipeline = VK_NULL_HANDLE;

                // cached gather pipeline
                VkDescriptorSetLayout gather_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout gather_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline gather_pipeline = VK_NULL_HANDLE;

                // cached gather pipeline for float normalization without shaderfloat64
                VkDescriptorSetLayout gather_f32_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout gather_f32_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline gather_f32_pipeline = VK_NULL_HANDLE;

                // cached form factor pipeline
                VkDescriptorSetLayout ff_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout ff_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline ff_pipeline = VK_NULL_HANDLE;

                // cached style-0 bounce pipeline
                VkDescriptorSetLayout bounce_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout bounce_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline bounce_pipeline = VK_NULL_HANDLE;
                VkDescriptorSetLayout ao_set_layout = VK_NULL_HANDLE;
                VkPipelineLayout ao_pipeline_layout = VK_NULL_HANDLE;
                VkPipeline ao_pipeline = VK_NULL_HANDLE;
                bool ao_parallel = false;

                bool has_float64 = false;
                int gather_f32_depth = 0;   // stack depth the cached kernel was built for
                bool gather_f32_single_style = false;
                bool gather_parallel = false;
                int gather_pcf = 1;
                int gather_f32_pcf = 1;
                int gather_f32_fallback_pcf = 1;
                uint32_t gather_width = 64;
                uint32_t gather_f32_width = 64;
                uint32_t gather_f32_fallback_width = 64;
                VkPipeline gather_f32_fallback_pipeline = VK_NULL_HANDLE;
                int gather_f32_fallback_depth = 0;

                std::string name;
                std::string error;
                // Outstanding work may still reference these objects. Leave this
                // device and its resources to process exit, not Vulkan cleanup.
                bool quarantined = false;
                std::string quarantine_error;
                int adapter_override = -1;
                bool initialized = false;
                bool ok = false;
            };

            device_state g;
            std::mutex g_mutex;
            DutyCycle duty;
            double duty_sleep_seconds = 0.0;

            void rest_before_submit()
            {
                const auto now = DutyCycle::Clock::now();
                const auto delay = duty.delay(now);
                if (delay <= DutyCycle::Duration::zero())
                    return;
#ifdef _WIN32
                // Sub-millisecond batches should not each sleep for a full
                // Windows timer tick. Never change the system timer period.
                struct Timer
                {
                    HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* HIGH_RESOLUTION */,
                                                           TIMER_MODIFY_STATE | SYNCHRONIZE);
                    ~Timer() { if (handle) CloseHandle(handle); }
                };
                static Timer timer;
                LARGE_INTEGER due;
                due.QuadPart = -1 - std::chrono::duration_cast<std::chrono::nanoseconds>(delay).count() / 100;
                if (!timer.handle || !SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE)
                    || WaitForSingleObject(timer.handle, INFINITE) != WAIT_OBJECT_0)
#endif
                    std::this_thread::sleep_for(delay);
                duty_sleep_seconds += std::chrono::duration<double>(DutyCycle::Clock::now() - now).count();
            }

            // Finite fence wait (15 s) so a wedged/TDR GPU driver (e.g. AMD Polaris)
            // never hangs sdHLRAD indefinitely and instead falls back to CPU cleanly.
            constexpr uint64_t GPU_FENCE_TIMEOUT_NS = 15ull * 1000000000ull;

            enum class vk_call { recording, submit, fence };

            // Caller holds g_mutex. Only QueueSubmit OOM explicitly guarantees
            // that no submitted resource / fence state was changed by failure.
            bool check_vk_locked(const char *scope, const char *call, VkResult result,
                                 vk_call kind = vk_call::recording)
            {
                if (result == VK_SUCCESS)
                    return true;
                const char *name = "unrecognized VkResult";
                switch (result)
                {
                case VK_NOT_READY: name = "VK_NOT_READY"; break;
                case VK_TIMEOUT: name = "VK_TIMEOUT"; break;
                case VK_ERROR_OUT_OF_HOST_MEMORY: name = "VK_ERROR_OUT_OF_HOST_MEMORY"; break;
                case VK_ERROR_OUT_OF_DEVICE_MEMORY: name = "VK_ERROR_OUT_OF_DEVICE_MEMORY"; break;
                case VK_ERROR_INITIALIZATION_FAILED: name = "VK_ERROR_INITIALIZATION_FAILED"; break;
                case VK_ERROR_DEVICE_LOST: name = "VK_ERROR_DEVICE_LOST"; break;
                default: break;
                }
                g.error = std::string(scope) + ": " + call + " returned " +
                    name + " (" + std::to_string(static_cast<int>(result)) + ")";
                const bool submit_oom = result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                                        result == VK_ERROR_OUT_OF_DEVICE_MEMORY;
                if (result == VK_ERROR_DEVICE_LOST || kind == vk_call::fence ||
                    (kind == vk_call::submit && !submit_oom))
                {
                    g.quarantined = true;
                    g.ok = false;
                    g.quarantine_error = g.error + "; Vulkan disabled for this RAD process";
                }
                return false;
            }

            bool queue_submit_locked(const char *scope, const VkSubmitInfo &submit, VkFence fence)
            {
                if (g.quarantined)
                    return false;
                if (duty.limited())
                {
                    rest_before_submit();
                    duty.submitted(DutyCycle::Clock::now());
                }
                return check_vk_locked(scope, "vkQueueSubmit",
                    g.fn.QueueSubmit(g.queue, 1, &submit, fence), vk_call::submit);
            }

            bool wait_fences_locked(const char *scope, uint32_t count, const VkFence *fences,
                                    VkQueryPool timestamps = VK_NULL_HANDLE)
            {
                const bool ok = !g.quarantined && check_vk_locked(scope, "vkWaitForFences",
                    g.fn.WaitForFences(g.device, count, fences, VK_TRUE, GPU_FENCE_TIMEOUT_NS),
                    vk_call::fence);
                if (ok && duty.limited())
                {
                    const auto done = DutyCycle::Clock::now();
                    double ns = 0;
                    if (timestamps)
                    {
                        uint64_t ticks[2] = {};
                        const auto result = g.fn.GetQueryPoolResults(g.device, timestamps, 0, 2, sizeof(ticks),
                            ticks, sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT);
                        if (result == VK_ERROR_DEVICE_LOST)
                            return check_vk_locked(scope, "vkGetQueryPoolResults", result);
                        if (result == VK_SUCCESS)
                            ns = elapsed_gpu_ns(ticks[0], ticks[1], g.timestamp_bits, g.timestamp_period);
                    }
                    duty.completed(done, ns);
                }
                return ok;
            }

            bool env_flag(const char *name)
            {
                const char *v = std::getenv(name);
                return v && v[0] && v[0] != '0';
            }

            void *load_loader_symbol(const char *name)
            {
#ifdef _WIN32
                return (void *)GetProcAddress((HMODULE)g.library, name);
#else
                return dlsym(g.library, name);
#endif
            }

            bool open_loader()
            {
#ifdef _WIN32
                g.library = (void *)LoadLibraryW(L"vulkan-1.dll");
#else
                g.library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
                if (!g.library)
                    g.library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#endif
                if (!g.library)
                {
                    g.error = "vulkan loader not found (no vulkan-capable driver installed)";
                    return false;
                }
                g.fn.GetInstanceProcAddr =
                    (PFN_vkGetInstanceProcAddr)load_loader_symbol("vkGetInstanceProcAddr");
                if (!g.fn.GetInstanceProcAddr)
                {
                    g.error = "vkGetInstanceProcAddr not found in the vulkan loader";
                    return false;
                }
                return true;
            }

            bool init_device_locked()
            {
                if (!open_loader())
                    return false;

                g.fn.CreateInstance =
                    (PFN_vkCreateInstance)g.fn.GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
                if (!g.fn.CreateInstance)
                {
                    g.error = "vkCreateInstance not resolvable";
                    return false;
                }

                VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
                app.pApplicationName = "ReSDHLT RAD";
                app.apiVersion = VK_API_VERSION_1_0;

                VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
                ici.pApplicationInfo = &app;
                const char *validation = "VK_LAYER_KHRONOS_validation";
                if (env_flag("SDHLT_GPU_DEBUG"))
                {
                    ici.enabledLayerCount = 1;
                    ici.ppEnabledLayerNames = &validation;
                }
                VkResult res = g.fn.CreateInstance(&ici, nullptr, &g.instance);
                if (res != VK_SUCCESS && ici.enabledLayerCount)
                {
                    // validation layer not installed; retry without it
                    ici.enabledLayerCount = 0;
                    res = g.fn.CreateInstance(&ici, nullptr, &g.instance);
                }
                if (res != VK_SUCCESS)
                {
                    g.error = "vkCreateInstance failed";
                    return false;
                }

                auto instance_fn = [&](const char *name)
                {
                    return g.fn.GetInstanceProcAddr(g.instance, name);
                };
                g.fn.EnumeratePhysicalDevices =
                    (PFN_vkEnumeratePhysicalDevices)instance_fn("vkEnumeratePhysicalDevices");
                g.fn.GetPhysicalDeviceProperties =
                    (PFN_vkGetPhysicalDeviceProperties)instance_fn("vkGetPhysicalDeviceProperties");
                g.fn.GetPhysicalDeviceFeatures =
                    (PFN_vkGetPhysicalDeviceFeatures)instance_fn("vkGetPhysicalDeviceFeatures");
                g.fn.GetPhysicalDeviceQueueFamilyProperties =
                    (PFN_vkGetPhysicalDeviceQueueFamilyProperties)instance_fn("vkGetPhysicalDeviceQueueFamilyProperties");
                g.fn.GetPhysicalDeviceMemoryProperties =
                    (PFN_vkGetPhysicalDeviceMemoryProperties)instance_fn("vkGetPhysicalDeviceMemoryProperties");
                g.fn.CreateDevice = (PFN_vkCreateDevice)instance_fn("vkCreateDevice");
                g.fn.GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)instance_fn("vkGetDeviceProcAddr");
                if (!g.fn.EnumeratePhysicalDevices || !g.fn.GetPhysicalDeviceProperties
                    || !g.fn.GetPhysicalDeviceQueueFamilyProperties
                    || !g.fn.GetPhysicalDeviceMemoryProperties
                    || !g.fn.CreateDevice || !g.fn.GetDeviceProcAddr)
                {
                    g.error = "vulkan instance functions not resolvable";
                    return false;
                }

                uint32_t count = 0;
                g.fn.EnumeratePhysicalDevices(g.instance, &count, nullptr);
                if (!count)
                {
                    g.error = "no vulkan physical devices";
                    return false;
                }
                std::vector<VkPhysicalDevice> devices(count);
                g.fn.EnumeratePhysicalDevices(g.instance, &count, devices.data());

                // pick the best usable device: discrete > integrated > other;
                // cpu implementations (llvmpipe, swiftshader) only when asked
                const bool allow_cpu = env_flag("SDHLT_GPU_WARP");
                int best_score = -1;
                VkPhysicalDeviceProperties best_props = {};
                for (uint32_t i = 0; i < count; i++)
                {
                    if (g.adapter_override >= 0 && (int)i != g.adapter_override)
                        continue;
                    VkPhysicalDeviceProperties props = {};
                    g.fn.GetPhysicalDeviceProperties(devices[i], &props);
                    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !allow_cpu)
                        continue;

                    uint32_t qcount = 0;
                    g.fn.GetPhysicalDeviceQueueFamilyProperties(devices[i], &qcount, nullptr);
                    std::vector<VkQueueFamilyProperties> families(qcount);
                    g.fn.GetPhysicalDeviceQueueFamilyProperties(devices[i], &qcount, families.data());
                    int family = -1;
                    for (uint32_t q = 0; q < qcount; q++)
                    {
                        if (families[q].queueFlags & VK_QUEUE_COMPUTE_BIT)
                        {
                            family = (int)q;
                            break;
                        }
                    }
                    if (family < 0)
                        continue;

                    int score = 0;
                    switch (props.deviceType)
                    {
                    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 3; break;
                    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 2; break;
                    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 1; break;
                    default: score = 0; break;
                    }
                    if (score > best_score)
                    {
                        best_score = score;
                        g.physical = devices[i];
                        g.queue_family = (uint32_t)family;
                        g.timestamp_bits = families[family].timestampValidBits;
                        g.timestamp_period = props.limits.timestampPeriod;
                        best_props = props;
                    }
                }
                if (best_score < 0)
                {
                    g.error = g.adapter_override >= 0
                        ? "requested gpu adapter not usable (needs a vulkan compute queue)"
                        : "no usable vulkan device with a compute queue";
                    return false;
                }
                g.name = best_props.deviceName;
                g.fn.GetPhysicalDeviceMemoryProperties(g.physical, &g.memory_properties);

                float priority = 1.0f;
                VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                qci.queueFamilyIndex = g.queue_family;
                qci.queueCount = 1;
                qci.pQueuePriorities = &priority;

                // the gather kernel replicates vectornormalize's double
                // sqrt/divide, so enable fp64 when the device has it
                VkPhysicalDeviceFeatures supported = {};
                if (g.fn.GetPhysicalDeviceFeatures)
                    g.fn.GetPhysicalDeviceFeatures(g.physical, &supported);
                VkPhysicalDeviceFeatures enabled = {};
                enabled.shaderFloat64 = supported.shaderFloat64;
                g.has_float64 = supported.shaderFloat64 == VK_TRUE;

                VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
                dci.queueCreateInfoCount = 1;
                dci.pQueueCreateInfos = &qci;
                dci.pEnabledFeatures = &enabled;
                if (g.fn.CreateDevice(g.physical, &dci, nullptr, &g.device) != VK_SUCCESS)
                {
                    g.error = "vkCreateDevice failed";
                    return false;
                }

                auto device_fn = [&](const char *name)
                {
                    return g.fn.GetDeviceProcAddr(g.device, name);
                };
                g.fn.GetDeviceQueue = (PFN_vkGetDeviceQueue)device_fn("vkGetDeviceQueue");
                g.fn.CreateBuffer = (PFN_vkCreateBuffer)device_fn("vkCreateBuffer");
                g.fn.DestroyBuffer = (PFN_vkDestroyBuffer)device_fn("vkDestroyBuffer");
                g.fn.GetBufferMemoryRequirements =
                    (PFN_vkGetBufferMemoryRequirements)device_fn("vkGetBufferMemoryRequirements");
                g.fn.AllocateMemory = (PFN_vkAllocateMemory)device_fn("vkAllocateMemory");
                g.fn.FreeMemory = (PFN_vkFreeMemory)device_fn("vkFreeMemory");
                g.fn.BindBufferMemory = (PFN_vkBindBufferMemory)device_fn("vkBindBufferMemory");
                g.fn.MapMemory = (PFN_vkMapMemory)device_fn("vkMapMemory");
                g.fn.UnmapMemory = (PFN_vkUnmapMemory)device_fn("vkUnmapMemory");
                g.fn.CreateShaderModule = (PFN_vkCreateShaderModule)device_fn("vkCreateShaderModule");
                g.fn.CreateDescriptorSetLayout =
                    (PFN_vkCreateDescriptorSetLayout)device_fn("vkCreateDescriptorSetLayout");
                g.fn.CreatePipelineLayout = (PFN_vkCreatePipelineLayout)device_fn("vkCreatePipelineLayout");
                g.fn.CreateComputePipelines =
                    (PFN_vkCreateComputePipelines)device_fn("vkCreateComputePipelines");
                g.fn.CreateDescriptorPool = (PFN_vkCreateDescriptorPool)device_fn("vkCreateDescriptorPool");
                g.fn.DestroyDescriptorPool =
                    (PFN_vkDestroyDescriptorPool)device_fn("vkDestroyDescriptorPool");
                g.fn.AllocateDescriptorSets =
                    (PFN_vkAllocateDescriptorSets)device_fn("vkAllocateDescriptorSets");
                g.fn.UpdateDescriptorSets = (PFN_vkUpdateDescriptorSets)device_fn("vkUpdateDescriptorSets");
                g.fn.ResetDescriptorPool = (PFN_vkResetDescriptorPool)device_fn("vkResetDescriptorPool");
                g.fn.CreateCommandPool = (PFN_vkCreateCommandPool)device_fn("vkCreateCommandPool");
                g.fn.ResetCommandPool = (PFN_vkResetCommandPool)device_fn("vkResetCommandPool");
                g.fn.ResetCommandBuffer = (PFN_vkResetCommandBuffer)device_fn("vkResetCommandBuffer");
                g.fn.AllocateCommandBuffers =
                    (PFN_vkAllocateCommandBuffers)device_fn("vkAllocateCommandBuffers");
                g.fn.BeginCommandBuffer = (PFN_vkBeginCommandBuffer)device_fn("vkBeginCommandBuffer");
                g.fn.EndCommandBuffer = (PFN_vkEndCommandBuffer)device_fn("vkEndCommandBuffer");
                g.fn.CmdBindPipeline = (PFN_vkCmdBindPipeline)device_fn("vkCmdBindPipeline");
                g.fn.CmdBindDescriptorSets =
                    (PFN_vkCmdBindDescriptorSets)device_fn("vkCmdBindDescriptorSets");
                g.fn.CmdPushConstants = (PFN_vkCmdPushConstants)device_fn("vkCmdPushConstants");
                g.fn.CmdDispatch = (PFN_vkCmdDispatch)device_fn("vkCmdDispatch");
                g.fn.CmdCopyBuffer = (PFN_vkCmdCopyBuffer)device_fn("vkCmdCopyBuffer");
                g.fn.CmdPipelineBarrier = (PFN_vkCmdPipelineBarrier)device_fn("vkCmdPipelineBarrier");
                g.fn.CreateFence = (PFN_vkCreateFence)device_fn("vkCreateFence");
                g.fn.DestroyFence = (PFN_vkDestroyFence)device_fn("vkDestroyFence");
                g.fn.ResetFences = (PFN_vkResetFences)device_fn("vkResetFences");
                g.fn.WaitForFences = (PFN_vkWaitForFences)device_fn("vkWaitForFences");
                g.fn.QueueSubmit = (PFN_vkQueueSubmit)device_fn("vkQueueSubmit");
                g.fn.CreateQueryPool = (PFN_vkCreateQueryPool)device_fn("vkCreateQueryPool");
                g.fn.DestroyQueryPool = (PFN_vkDestroyQueryPool)device_fn("vkDestroyQueryPool");
                g.fn.CmdResetQueryPool = (PFN_vkCmdResetQueryPool)device_fn("vkCmdResetQueryPool");
                g.fn.CmdWriteTimestamp = (PFN_vkCmdWriteTimestamp)device_fn("vkCmdWriteTimestamp");
                g.fn.GetQueryPoolResults = (PFN_vkGetQueryPoolResults)device_fn("vkGetQueryPoolResults");

                g.fn.GetDeviceQueue(g.device, g.queue_family, 0, &g.queue);

                VkCommandPoolCreateInfo cpci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
                cpci.queueFamilyIndex = g.queue_family;
                cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                if (g.fn.CreateCommandPool(g.device, &cpci, nullptr, &g.command_pool) != VK_SUCCESS)
                {
                    g.error = "vkCreateCommandPool failed";
                    return false;
                }
                VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
                cbai.commandPool = g.command_pool;
                cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                cbai.commandBufferCount = 1;
                if (g.fn.AllocateCommandBuffers(g.device, &cbai, &g.command_buffer) != VK_SUCCESS)
                {
                    g.error = "vkAllocateCommandBuffers failed";
                    return false;
                }
                VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                if (g.fn.CreateFence(g.device, &fci, nullptr, &g.fence) != VK_SUCCESS)
                {
                    g.error = "vkCreateFence failed";
                    return false;
                }
                return true;
            }

#ifdef _WIN32
            // Overlays (RivaTuner, OBS, Overwolf, Steam, vendor panels) hook
            // every Vulkan process through implicit layers, and a broken one
            // takes RAD down with an access violation inside vkCreateInstance.
            // RAD draws nothing on screen, so it opts out of them unless the
            // variable is already set. SDHLT_GPU_LAYERS=1 keeps them.
            void disable_implicit_layers()
            {
                if (env_flag("SDHLT_GPU_LAYERS"))
                    return;
                if (GetEnvironmentVariableA("VK_LOADER_LAYERS_DISABLE", nullptr, 0))
                    return;
                SetEnvironmentVariableA("VK_LOADER_LAYERS_DISABLE", "~implicit~");
            }
#endif

#ifdef _MSC_VER
            // A crash inside the driver or a layer would otherwise end RAD with
            // no message at all. Caught here it becomes one more init error,
            // and RAD goes on with the CPU. Nothing is torn down afterwards, so
            // the half-built instance is simply left alone.
            bool init_device_guarded(unsigned long *code)
            {
                __try
                {
                    if (env_flag("SDHLT_GPU_FAULTTEST"))
                        *(volatile int *)nullptr = 0;
                    return init_device_locked();
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    *code = GetExceptionCode();
                    return false;
                }
            }
#endif

            bool ensure_device_locked()
            {
                if (g.quarantined)
                    return false;
                if (!g.initialized)
                {
                    g.initialized = true;
#ifdef _WIN32
                    disable_implicit_layers();
#endif
#ifdef _MSC_VER
                    unsigned long code = 0;
                    g.ok = init_device_guarded(&code);
                    if (code)
                    {
                        char text[128];
                        snprintf(text, sizeof(text),
                                 "the vulkan driver crashed while starting (exception 0x%08lX)",
                                 code);
                        g.error = text;
                        g.ok = false;
                    }
#else
                    g.ok = init_device_locked();
#endif
                }
                return g.ok;
            }

            struct gpu_buffer
            {
                VkBuffer buffer = VK_NULL_HANDLE;
                VkDeviceMemory memory = VK_NULL_HANDLE;
                void *mapped = nullptr; // only for host visible buffers
                VkDeviceSize capacity = 0;

                void destroy()
                {
                    if (g.quarantined)
                        return;
                    if (buffer)
                        g.fn.DestroyBuffer(g.device, buffer, nullptr);
                    if (memory)
                    {
                        if (mapped)
                            g.fn.UnmapMemory(g.device, memory);
                        g.fn.FreeMemory(g.device, memory, nullptr);
                    }
                    buffer = VK_NULL_HANDLE;
                    memory = VK_NULL_HANDLE;
                    mapped = nullptr;
                    capacity = 0;
                }
            };

            int find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags wanted)
            {
                for (uint32_t i = 0; i < g.memory_properties.memoryTypeCount; i++)
                {
                    if ((type_bits & (1u << i))
                        && (g.memory_properties.memoryTypes[i].propertyFlags & wanted) == wanted)
                        return (int)i;
                }
                return -1;
            }

            bool create_buffer(gpu_buffer &out, VkDeviceSize size, VkBufferUsageFlags usage,
                               VkMemoryPropertyFlags properties, bool map)
            {
                if (g.quarantined)
                    return false;
                VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
                bci.size = size;
                bci.usage = usage;
                bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
                if (g.fn.CreateBuffer(g.device, &bci, nullptr, &out.buffer) != VK_SUCCESS)
                    return false;

                VkMemoryRequirements req = {};
                g.fn.GetBufferMemoryRequirements(g.device, out.buffer, &req);
                int type = find_memory_type(req.memoryTypeBits, properties);
                if (type < 0 && (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                {
                    // no device local heap for this buffer (software devices);
                    // any host visible type still works, only slower
                    properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                        | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                    type = find_memory_type(req.memoryTypeBits, properties);
                }
                if (type < 0)
                {
                    out.destroy();
                    return false;
                }

                VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                mai.allocationSize = req.size;
                mai.memoryTypeIndex = (uint32_t)type;
                if (g.fn.AllocateMemory(g.device, &mai, nullptr, &out.memory) != VK_SUCCESS)
                {
                    out.destroy();
                    return false;
                }
                if (g.fn.BindBufferMemory(g.device, out.buffer, out.memory, 0) != VK_SUCCESS)
                {
                    out.destroy();
                    return false;
                }
                out.capacity = size;
                if (!map)
                    return true;
                if (g.fn.MapMemory(g.device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped)
                    != VK_SUCCESS)
                {
                    out.destroy();
                    return false;
                }
                return true;
            }

            bool create_host_buffer(gpu_buffer &out, VkDeviceSize size)
            {
                return create_buffer(out, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                     | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            }

            bool submit_copy_locked(VkBuffer source, VkBuffer destination, VkDeviceSize size,
                                    const char *what)
            {
                if (g.quarantined || !check_vk_locked(what, "vkResetCommandPool",
                        g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                    return false;
                VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                if (!check_vk_locked(what, "vkBeginCommandBuffer",
                        g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                    return false;
                VkBufferCopy region = {0, 0, size};
                g.fn.CmdCopyBuffer(g.command_buffer, source, destination, 1, &region);
                VkMemoryBarrier to_compute = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                to_compute.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_compute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                        &to_compute, 0, nullptr, 0, nullptr);
                if (!check_vk_locked(what, "vkEndCommandBuffer", g.fn.EndCommandBuffer(g.command_buffer))
                    || !check_vk_locked(what, "vkResetFences", g.fn.ResetFences(g.device, 1, &g.fence)))
                    return false;
                VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &g.command_buffer;
                return queue_submit_locked(what, submit, g.fence) &&
                       wait_fences_locked(what, 1, &g.fence);
            }

            bool upload_device_buffer_locked(gpu_buffer &destination, const void *data,
                                              size_t size, VkBufferUsageFlags usage,
                                              const char *what)
            {
                const VkDeviceSize bytes = size ? (VkDeviceSize)size : 16;
                if (!create_buffer(destination, bytes,
                                   usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false))
                {
                    g.error = std::string(what) + ": device-local buffer creation failed";
                    return false;
                }
                if (!size)
                    return true;

                gpu_buffer staging;
                if (!create_buffer(staging, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                   | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true))
                {
                    destination.destroy();
                    g.error = std::string(what) + ": staging buffer creation failed";
                    return false;
                }
                std::memcpy(staging.mapped, data, size);
                const bool ok = submit_copy_locked(staging.buffer, destination.buffer, bytes, what);
                staging.destroy();
                if (!ok)
                    destination.destroy();
                return ok;
            }

            struct StorageUpload
            {
                gpu_buffer *target;
                const void *data;
                size_t size;
            };

            // One bounded staging allocation and one queue submission for
            // the resident gather tables. The dedicated buffers and shader
            // bindings do not change, so this is independent of the kernel.
            bool upload_storage_batch_locked(const StorageUpload *blocks, size_t count,
                                             const char *scope)
            {
                constexpr size_t staging_limit = 32u * 1024u * 1024u;
                static const bool disabled = [] {
                    const char *v = std::getenv("SDHLT_GPU_BATCH_UPLOAD");
                    return v && !std::strcmp(v, "0");
                }();
                size_t bytes = 0;
                bool batch = !disabled;
                for (size_t i = 0; i < count && batch; ++i)
                {
                    if ((blocks[i].size & 3) || blocks[i].size > staging_limit - bytes)
                        batch = false;
                    else
                        bytes += blocks[i].size;
                }
                if (!batch)
                {
                    for (size_t i = 0; i < count; ++i)
                    {
                        blocks[i].target->destroy();
                        if (!upload_device_buffer_locked(*blocks[i].target, blocks[i].data, blocks[i].size,
                                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, scope))
                            return false;
                    }
                    return true;
                }

                for (size_t i = 0; i < count; ++i)
                {
                    gpu_buffer &target = *blocks[i].target;
                    const VkDeviceSize need = blocks[i].size ? blocks[i].size : 16;
                    if (target.capacity < need)
                    {
                        target.destroy();
                        if (!create_buffer(target, need, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false))
                        {
                            g.error = std::string(scope) + ": device buffer allocation failed";
                            return false;
                        }
                    }
                }
                if (!bytes)
                    return true;

                gpu_buffer staging;
                if (!create_buffer(staging, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true))
                {
                    g.error = std::string(scope) + ": batch staging allocation failed";
                    return false;
                }
                auto submit = [&]() {
                    if (!check_vk_locked(scope, "vkResetCommandPool",
                                         g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                        return false;
                    VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    if (!check_vk_locked(scope, "vkBeginCommandBuffer", g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                        return false;
                    size_t offset = 0;
                    for (size_t i = 0; i < count; ++i)
                    {
                        const size_t size = blocks[i].size;
                        if (!size)
                            continue;
                        std::memcpy(static_cast<char*>(staging.mapped) + offset, blocks[i].data, size);
                        VkBufferCopy region = {offset, 0, size};
                        g.fn.CmdCopyBuffer(g.command_buffer, staging.buffer, blocks[i].target->buffer, 1, &region);
                        offset += size;
                    }
                    VkMemoryBarrier to_compute = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                    to_compute.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    to_compute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                    g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                            &to_compute, 0, nullptr, 0, nullptr);
                    if (!check_vk_locked(scope, "vkEndCommandBuffer", g.fn.EndCommandBuffer(g.command_buffer))
                        || !check_vk_locked(scope, "vkResetFences", g.fn.ResetFences(g.device, 1, &g.fence)))
                        return false;
                    VkSubmitInfo info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                    info.commandBufferCount = 1;
                    info.pCommandBuffers = &g.command_buffer;
                    return queue_submit_locked(scope, info, g.fence) && wait_fences_locked(scope, 1, &g.fence);
                };
                const bool ok = submit();
                staging.destroy(); // quarantine keeps any uncertain submission resources alive
                return ok;
            }

            bool ensure_descriptor_pool_locked()
            {
                if (g.descriptor_pool)
                    return true;
                VkDescriptorPoolSize pool_size = {};
                pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                pool_size.descriptorCount = 64;
                VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                dpci.maxSets = 8;
                dpci.poolSizeCount = 1;
                dpci.pPoolSizes = &pool_size;
                if (g.fn.CreateDescriptorPool(g.device, &dpci, nullptr, &g.descriptor_pool) != VK_SUCCESS)
                {
                    g.error = "vkCreateDescriptorPool failed";
                    return false;
                }
                return true;
            }

            // builds a compute pipeline with `bindings` storage buffers and a
            // push constant range of push_size bytes
            bool create_compute_pipeline(const void *spirv, size_t spirv_size, uint32_t bindings,
                                         uint32_t push_size, const char *what,
                                         VkDescriptorSetLayout &set_layout,
                                         VkPipelineLayout &pipeline_layout, VkPipeline &pipeline,
                                         int32_t pcf = 0, bool reuse_layout = false,
                                         uint32_t gather_width = 0)
            {
                if (!reuse_layout)
                {
                    std::vector<VkDescriptorSetLayoutBinding> binding_desc(bindings);
                    for (uint32_t i = 0; i < bindings; i++)
                    {
                        binding_desc[i].binding = i;
                        binding_desc[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                        binding_desc[i].descriptorCount = 1;
                        binding_desc[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
                    }
                    VkDescriptorSetLayoutCreateInfo dslci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
                    dslci.bindingCount = bindings;
                    dslci.pBindings = binding_desc.data();
                    if (g.fn.CreateDescriptorSetLayout(g.device, &dslci, nullptr, &set_layout) != VK_SUCCESS)
                    {
                        g.error = std::string("vkCreateDescriptorSetLayout failed (") + what + ")";
                        return false;
                    }

                    VkPushConstantRange push = {};
                    push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
                    push.size = push_size;

                    VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                    plci.setLayoutCount = 1;
                    plci.pSetLayouts = &set_layout;
                    plci.pushConstantRangeCount = 1;
                    plci.pPushConstantRanges = &push;
                    if (g.fn.CreatePipelineLayout(g.device, &plci, nullptr, &pipeline_layout) != VK_SUCCESS)
                    {
                        g.error = std::string("vkCreatePipelineLayout failed (") + what + ")";
                        return false;
                    }
                }
                else if (pipeline_layout == VK_NULL_HANDLE)
                {
                    g.error = std::string("missing reusable pipeline layout (") + what + ")";
                    return false;
                }

                VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                smci.codeSize = spirv_size;
                smci.pCode = (const uint32_t *)spirv;
                VkShaderModule module = VK_NULL_HANDLE;
                if (g.fn.CreateShaderModule(g.device, &smci, nullptr, &module) != VK_SUCCESS)
                {
                    g.error = std::string("vkCreateShaderModule failed (") + what + ")";
                    return false;
                }

                VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                cpci.stage.module = module;
                cpci.stage.pName = "main";
                // Specialize away all tap loops in the default gather path.
                struct Specialization { int32_t pcf; uint32_t width; };
                const Specialization data = {pcf, gather_width};
                static_assert(sizeof(data) == 8, "gather specialization must contain two words");
                const VkSpecializationMapEntry entries[] = {{0, 0, sizeof(pcf)}, {1, 4, sizeof(gather_width)}};
                const VkSpecializationInfo spec = {
                    gather_width ? 2u : 1u, entries, gather_width ? sizeof(data) : sizeof(pcf), &data
                };
                if (pcf > 0)
                    cpci.stage.pSpecializationInfo = &spec;
                cpci.layout = pipeline_layout;
                if (g.fn.CreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &cpci, nullptr,
                                                &pipeline) != VK_SUCCESS)
                {
                    g.error = std::string("vkCreateComputePipelines failed (") + what + ")";
                    return false;
                }
                return true;
            }

            bool ensure_trace_pipeline_locked()
            {
                if (g.trace_pipeline)
                    return true;
                return ensure_descriptor_pool_locked()
                    && create_compute_pipeline(g_trace_bsp_spirv, g_trace_bsp_spirv_size, 3, 4,
                                               "trace_bsp", g.trace_set_layout,
                                               g.trace_pipeline_layout, g.trace_pipeline);
            }

            struct gather_variant
            {
                int depth;
                const unsigned char *spirv;
                unsigned int size;
                const char *name;
            };

            const gather_variant *pick_gather_variant(int tree_depth)
            {
                static const gather_variant variants[] = {
                    {16, g_gather_f32_d16_spirv, g_gather_f32_d16_spirv_size, "gather_f32_d16"},
                    {24, g_gather_f32_d24_spirv, g_gather_f32_d24_spirv_size, "gather_f32_d24"},
                    {32, g_gather_f32_d32_spirv, g_gather_f32_d32_spirv_size, "gather_f32_d32"},
                    {48, g_gather_f32_d48_spirv, g_gather_f32_d48_spirv_size, "gather_f32_d48"},
                    {64, g_gather_f32_d64_spirv, g_gather_f32_d64_spirv_size, "gather_f32_d64"},
                    {96, g_gather_f32_d96_spirv, g_gather_f32_d96_spirv_size, "gather_f32_d96"},
                    {128, g_gather_f32_d128_spirv, g_gather_f32_d128_spirv_size, "gather_f32_d128"},
                    {192, g_gather_f32_d192_spirv, g_gather_f32_d192_spirv_size, "gather_f32_d192"},
                };
                for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); i++)
                {
                    if (tree_depth <= variants[i].depth)
                        return &variants[i];
                }
                return nullptr;
            }

            bool ensure_gather_pipeline_locked(bool float_normalize, int tree_depth, bool single_style,
                                               int32_t pcf, uint32_t width, bool parallel)
            {
                if (float_normalize)
                {
                    // On deep BSP trees (> 32), run the compact d32 kernel first
                    // (4x smaller per-thread stack -> much higher GPU occupancy)
                    // and only re-dispatch the rare items that overflow d32 on
                    // the deep fallback pipeline.
                    const int fast_depth = tree_depth > 32 ? 32 : tree_depth;
                    const bool use_s1 = single_style && (fast_depth <= 32);
                    const gather_variant s1_var = {32, g_gather_f32_s1_d32_spirv, g_gather_f32_s1_d32_spirv_size, "gather_f32_s1_d32"};
                    const gather_variant parallel_var = {32, g_gather_parallel_spirv, g_gather_parallel_spirv_size, "gather_parallel"};
                    const gather_variant *v = parallel ? &parallel_var : use_s1 ? &s1_var : pick_gather_variant(fast_depth);
                    if (!v)
                    {
                        g.error = "gather_begin: bsp tree depth " + std::to_string(tree_depth)
                            + " exceeds the deepest kernel variant (192)";
                        return false;
                    }
                    if (!g.gather_f32_pipeline || g.gather_f32_depth != v->depth || g.gather_f32_single_style != use_s1
                        || g.gather_f32_pcf != pcf || g.gather_f32_width != width || g.gather_parallel != parallel)
                    {
                        g.gather_f32_pipeline = VK_NULL_HANDLE;
                        g.gather_parallel = parallel;
                        g.gather_f32_depth = v->depth;
                        g.gather_f32_single_style = use_s1;
                        g.gather_f32_pcf = pcf;
                        g.gather_f32_width = width;
                        if (!ensure_descriptor_pool_locked()
                            || !create_compute_pipeline(v->spirv, v->size,
                                                        11, 32, v->name, g.gather_f32_set_layout,
                                                        g.gather_f32_pipeline_layout,
                                                        g.gather_f32_pipeline, pcf, false, width))
                            return false;
                    }
                    return true;
                }
                if (g.gather_pipeline && g.gather_pcf == pcf && g.gather_width == width)
                    return true;
                g.gather_pipeline = VK_NULL_HANDLE;
                g.gather_pcf = pcf;
                g.gather_width = width;
                if (!g.has_float64)
                {
                    g.error = "the fp64-parity gather kernel (SDHLT_GPU_FP64_NORMALIZE=1) "
                              "needs the shaderFloat64 device feature; this device lacks it";
                    return false;
                }
                return ensure_descriptor_pool_locked()
                    && create_compute_pipeline(g_gather_spirv, g_gather_spirv_size, 11, 32,
                                               "gather", g.gather_set_layout,
                                               g.gather_pipeline_layout, g.gather_pipeline, pcf, false, width);
            }

            // Usually only primary d32 is needed, even on a deeper tree.
            // Create the deep pipeline after the first primary fence reports
            // a real overflow, and borrow the identically defined layout.
            bool ensure_gather_fallback_pipeline_locked(const gather_variant &variant, int32_t pcf, uint32_t width,
                                                        VkDescriptorSetLayout set_layout,
                                                        VkPipelineLayout pipeline_layout,
                                                        gather_batch_metrics *metrics)
            {
                if (g.gather_f32_fallback_pipeline && g.gather_f32_fallback_depth == variant.depth
                    && g.gather_f32_fallback_pcf == pcf && g.gather_f32_fallback_width == width)
                    return true;
                g.gather_f32_fallback_pipeline = VK_NULL_HANDLE;
                const auto setup_started = std::chrono::steady_clock::now();
                if (!create_compute_pipeline(variant.spirv, variant.size, 11, 32, variant.name,
                                             set_layout, pipeline_layout,
                                             g.gather_f32_fallback_pipeline, pcf, true, width))
                    return false;
                if (metrics)
                {
                    metrics->deep_pipeline_created = true;
                    metrics->deep_pipeline_setup_seconds = std::chrono::duration< double >(
                        std::chrono::steady_clock::now() - setup_started).count();
                }
                g.gather_f32_fallback_depth = variant.depth;
                g.gather_f32_fallback_pcf = pcf;
                g.gather_f32_fallback_width = width;
                return true;
            }

            bool ensure_ff_pipeline_locked()
            {
                if (g.ff_pipeline)
                    return true;
                if (!g.has_float64)
                {
                    g.error = "form-factor kernel needs the shaderFloat64 device feature; "
                              "this device lacks it";
                    return false;
                }
                return ensure_descriptor_pool_locked()
                    && create_compute_pipeline(g_formfactor_spirv, g_formfactor_spirv_size, 6, 4,
                                               "formfactor", g.ff_set_layout,
                                               g.ff_pipeline_layout, g.ff_pipeline);
            }

            bool ensure_bounce_pipeline_locked()
            {
                if (g.bounce_pipeline)
                    return true;
                return ensure_descriptor_pool_locked()
                    && create_compute_pipeline(g_bounce_spirv, g_bounce_spirv_size, 5, 8,
                                               "bounce", g.bounce_set_layout,
                                               g.bounce_pipeline_layout, g.bounce_pipeline);
            }
        }

        bool available()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            return ensure_device_locked();
        }

        void set_adapter_override(int index)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g.adapter_override = index;
        }

        void set_duty_cycle(int percent)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            duty = DutyCycle(percent >= 1 && percent <= 100 ? percent : 100);
            duty_sleep_seconds = 0.0;
        }

        duty_metrics get_duty_metrics()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            return { duty.active_seconds(), duty_sleep_seconds, duty.submissions(), duty.longest_seconds(),
                     duty.charged_seconds(), duty.measured_seconds(), duty.measured_count(), g.initialized };
        }

        std::string device_name()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            return g.name;
        }

        std::string last_error()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            return g.quarantined ? g.quarantine_error : g.error;
        }

        bool trace_batch(const std::vector<tnode_gpu> &tnodes,
                         const std::vector<trace_segment> &segments,
                         std::vector<trace_result> &results)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            results.clear();
            if (g.quarantined)
                return false;
            if (!ensure_device_locked() || !ensure_trace_pipeline_locked())
                return false;
            if (tnodes.empty() || segments.empty())
            {
                g.error = "trace_batch: empty input";
                return false;
            }

            const VkDeviceSize results_size = segments.size() * sizeof(trace_result);
            gpu_buffer tnode_buf, segment_buf, result_buf, readback_buf;
            auto destroy_all = [&]()
            {
                tnode_buf.destroy();
                segment_buf.destroy();
                result_buf.destroy();
                readback_buf.destroy();
            };
            // inputs are read once each, host visible is fine; the results are
            // written by every thread, so they stage in device local memory
            // and cross the bus once in a copy
            bool ok = create_host_buffer(tnode_buf, tnodes.size() * sizeof(tnode_gpu))
                && create_host_buffer(segment_buf, segments.size() * sizeof(trace_segment))
                && create_buffer(result_buf, results_size,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                && create_buffer(readback_buf, results_size,
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            if (!ok)
            {
                g.error = "trace_batch: buffer creation failed";
                destroy_all();
                return false;
            }
            std::memcpy(tnode_buf.mapped, tnodes.data(), tnodes.size() * sizeof(tnode_gpu));
            std::memcpy(segment_buf.mapped, segments.data(), segments.size() * sizeof(trace_segment));

            if (!check_vk_locked("trace_batch", "vkResetDescriptorPool",
                    g.fn.ResetDescriptorPool(g.device, g.descriptor_pool, 0)))
            {
                destroy_all();
                return false;
            }
            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = g.descriptor_pool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &g.trace_set_layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, &set) != VK_SUCCESS)
            {
                g.error = "trace_batch: descriptor set allocation failed";
                destroy_all();
                return false;
            }

            VkDescriptorBufferInfo infos[3] = {
                {tnode_buf.buffer, 0, VK_WHOLE_SIZE},
                {segment_buf.buffer, 0, VK_WHOLE_SIZE},
                {result_buf.buffer, 0, VK_WHOLE_SIZE},
            };
            VkWriteDescriptorSet writes[3] = {};
            for (uint32_t i = 0; i < 3; i++)
            {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            g.fn.UpdateDescriptorSets(g.device, 3, writes, 0, nullptr);

            if (!check_vk_locked("trace_batch", "vkResetCommandPool",
                    g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
            {
                destroy_all();
                return false;
            }
            VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (!check_vk_locked("trace_batch", "vkBeginCommandBuffer",
                    g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
            {
                destroy_all();
                return false;
            }
            g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.trace_pipeline);
            g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       g.trace_pipeline_layout, 0, 1, &set, 0, nullptr);
            const uint32_t count = (uint32_t)segments.size();
            g.fn.CmdPushConstants(g.command_buffer, g.trace_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &count);
            g.fn.CmdDispatch(g.command_buffer, (count + 63) / 64, 1, 1);

            VkMemoryBarrier to_copy = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
            VkBufferCopy region = {0, 0, results_size};
            g.fn.CmdCopyBuffer(g.command_buffer, result_buf.buffer, readback_buf.buffer, 1, &region);
            VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
            if (!check_vk_locked("trace_batch", "vkEndCommandBuffer",
                    g.fn.EndCommandBuffer(g.command_buffer)))
            {
                destroy_all();
                return false;
            }

            if (!check_vk_locked("trace_batch", "vkResetFences",
                    g.fn.ResetFences(g.device, 1, &g.fence)))
            {
                destroy_all();
                return false;
            }
            VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &g.command_buffer;
            if (!queue_submit_locked("trace_batch", submit, g.fence) ||
                !wait_fences_locked("trace_batch", 1, &g.fence))
            {
                destroy_all();
                return false;
            }

            results.resize(segments.size());
            std::memcpy(results.data(), readback_buf.mapped, (size_t)results_size);

            destroy_all();
            return true;
        }

        namespace
        {
            struct trace_session
            {
                bool active = false;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                VkDescriptorSet set = VK_NULL_HANDLE;
                gpu_buffer tnode_buf, segment_buf, result_buf, readback_buf;
                uint32_t max_segments = 0;
            };
            trace_session tsess;

            void trace_end_locked()
            {
                if (g.quarantined)
                    return;
                tsess.tnode_buf.destroy();
                tsess.segment_buf.destroy();
                tsess.result_buf.destroy();
                tsess.readback_buf.destroy();
                if (tsess.pool)
                {
                    g.fn.DestroyDescriptorPool(g.device, tsess.pool, nullptr);
                    tsess.pool = VK_NULL_HANDLE;
                }
                tsess.set = VK_NULL_HANDLE;
                tsess.max_segments = 0;
                tsess.active = false;
            }
        }

        bool trace_begin(const std::vector<tnode_gpu> &tnodes, uint32_t max_segments)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g.quarantined)
                return false;
            trace_end_locked();
            if (!ensure_device_locked() || !ensure_trace_pipeline_locked())
                return false;
            if (tnodes.empty() || max_segments == 0)
            {
                g.error = "trace_begin: empty input";
                return false;
            }
            const VkDeviceSize seg_size = (VkDeviceSize)max_segments * sizeof(trace_segment);
            const VkDeviceSize res_size = (VkDeviceSize)max_segments * sizeof(trace_result);
            bool ok = upload_device_buffer_locked(tsess.tnode_buf, tnodes.data(),
                                                  tnodes.size() * sizeof(tnode_gpu),
                                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                  "trace_begin tnodes")
                && create_host_buffer(tsess.segment_buf, seg_size)
                && create_buffer(tsess.result_buf, res_size,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                && create_buffer(tsess.readback_buf, res_size,
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            if (!ok)
            {
                trace_end_locked();
                return false;
            }
            VkDescriptorPoolSize pool_size = {};
            pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            pool_size.descriptorCount = 3;
            VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dpci.maxSets = 1;
            dpci.poolSizeCount = 1;
            dpci.pPoolSizes = &pool_size;
            if (g.fn.CreateDescriptorPool(g.device, &dpci, nullptr, &tsess.pool) != VK_SUCCESS)
            {
                g.error = "trace_begin: descriptor pool creation failed";
                trace_end_locked();
                return false;
            }
            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = tsess.pool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &g.trace_set_layout;
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, &tsess.set) != VK_SUCCESS)
            {
                g.error = "trace_begin: descriptor set allocation failed";
                trace_end_locked();
                return false;
            }
            VkDescriptorBufferInfo infos[3] = {
                {tsess.tnode_buf.buffer, 0, VK_WHOLE_SIZE},
                {tsess.segment_buf.buffer, 0, VK_WHOLE_SIZE},
                {tsess.result_buf.buffer, 0, VK_WHOLE_SIZE},
            };
            VkWriteDescriptorSet writes[3] = {};
            for (uint32_t i = 0; i < 3; i++)
            {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = tsess.set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            g.fn.UpdateDescriptorSets(g.device, 3, writes, 0, nullptr);
            tsess.max_segments = max_segments;
            tsess.active = true;
            return true;
        }

        bool trace_run(const trace_segment *segments, size_t count,
                       std::vector<trace_result> &results)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            results.clear();
            if (g.quarantined)
                return false;
            if (!tsess.active || count == 0 || count > tsess.max_segments)
            {
                g.error = "trace_run: invalid session or count";
                return false;
            }
            const VkDeviceSize res_size = (VkDeviceSize)count * sizeof(trace_result);
            std::memcpy(tsess.segment_buf.mapped, segments, count * sizeof(trace_segment));

            if (!check_vk_locked("trace_run", "vkResetCommandPool",
                    g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                return false;
            VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (!check_vk_locked("trace_run", "vkBeginCommandBuffer",
                    g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                return false;
            g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.trace_pipeline);
            g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       g.trace_pipeline_layout, 0, 1, &tsess.set, 0, nullptr);
            const uint32_t n = (uint32_t)count;
            g.fn.CmdPushConstants(g.command_buffer, g.trace_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n);
            g.fn.CmdDispatch(g.command_buffer, (n + 63) / 64, 1, 1);

            VkMemoryBarrier to_copy = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
            VkBufferCopy region = {0, 0, res_size};
            g.fn.CmdCopyBuffer(g.command_buffer, tsess.result_buf.buffer, tsess.readback_buf.buffer, 1, &region);
            VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
            if (!check_vk_locked("trace_run", "vkEndCommandBuffer",
                    g.fn.EndCommandBuffer(g.command_buffer)))
                return false;

            if (!check_vk_locked("trace_run", "vkResetFences",
                    g.fn.ResetFences(g.device, 1, &g.fence)))
                return false;
            VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &g.command_buffer;
            if (!queue_submit_locked("trace_run", submit, g.fence) ||
                !wait_fences_locked("trace_run", 1, &g.fence))
                return false;
            results.resize(count);
            std::memcpy(results.data(), tsess.readback_buf.mapped, (size_t)res_size);
            return true;
        }

        void trace_end()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            trace_end_locked();
        }

        // ===== resident gather session =====

        namespace
        {
            // must cover the deepest root to leaf path of the tnode tree;
            // keep in sync with trace_stack_size in shaders/trace_libglsl
            constexpr int kernel_trace_stack = 192;
            constexpr uint32_t gather_stack_overflow = 2u; // trace_lib.glsl

            struct gather_session
            {
                bool active = false;
                VkDescriptorPool pool = VK_NULL_HANDLE; // owned; the shared
                // pool is reset wholesale by the one shot batches
                VkDescriptorSet set = VK_NULL_HANDLE;
                gpu_buffer scene_bufs[8]; // tnodes, lightleafs, lights, sun,
                                          // sky, vis list, face gap, vis range
                gpu_buffer item_buf, near_buf, result_buf, readback_buf;
                VkPipeline pipeline = VK_NULL_HANDLE;              // fp64 or f32 variant
                const gather_variant *fallback_variant = nullptr;   // replay only if d32 really overflows
                int32_t pcf = 1;                                   // identical specialization for both stages
                uint32_t workgroup_width = 64;
                bool parallel = false;
                VkPipelineLayout pipeline_layout = VK_NULL_HANDLE; // (unowned)
                uint32_t max_items = 0;
                uint32_t max_near = 0;
                uint32_t num_lightleafs = 0;
                uint32_t sky_lighting_fix = 0;
                int32_t sky_step_match = 0;
                float indirect_sun = 0;
                uint32_t num_sky_normals = 0;
                float light_skip = 0;
            };
            gather_session gsess;

            struct formfactor_session
            {
                struct slot
                {
                    VkDescriptorSet set = VK_NULL_HANDLE;
                    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
                    VkFence fence = VK_NULL_HANDLE;
                    gpu_buffer pair_buf;
                    gpu_buffer result_buf;
                    gpu_buffer readback_buf;
                    uint32_t pair_count = 0;
                    bool submitted = false;
                };
                bool active = false;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                gpu_buffer scene_bufs[4];
                slot slots[2];
                uint32_t max_pairs = 0;
            };
            formfactor_session ffsess;

            // The deep dispatch is authoritative for both radiance and its
            // CPU near work. Replacing neither or only one can silently
            // consume provisional results. Validate before mutating outputs.
            const char *commit_gather_retry(std::vector<gather_result_gpu> &results,
                                            std::vector<near_pair> &near_pairs,
                                            const std::vector<uint32_t> &retry_idx,
                                            const gather_result_gpu *retry_results,
                                            const near_pair *retry_near, uint32_t retry_near_count,
                                            uint32_t near_capacity)
            {
                if (retry_near_count > near_capacity)
                    return "gather_batch: fallback near pair buffer overflow";
                for (size_t k = 0; k < retry_idx.size(); ++k)
                    if ((retry_results[k].pad0 & gather_stack_overflow) != 0u)
                        return "gather_batch: traversal overflow after fallback";
                for (const near_pair &pair : near_pairs)
                    if (pair.item >= results.size())
                        return "gather_batch: primary near pair item out of range";
                for (uint32_t p = 0; p < retry_near_count; ++p)
                    if (retry_near[p].item >= retry_idx.size())
                        return "gather_batch: fallback near pair item out of range";

                std::vector<uint8_t> is_retry(results.size(), 0);
                for (size_t k = 0; k < retry_idx.size(); ++k)
                {
                    is_retry[retry_idx[k]] = 1;
                    results[retry_idx[k]] = retry_results[k];
                }
                size_t keep = 0;
                for (const near_pair &pair : near_pairs)
                    if (!is_retry[pair.item])
                        near_pairs[keep++] = pair;
                near_pairs.resize(keep);
                for (uint32_t p = 0; p < retry_near_count; ++p)
                {
                    near_pair pair = retry_near[p];
                    pair.item = retry_idx[pair.item];
                    near_pairs.push_back(pair);
                }
                return nullptr;
            }

            int tnode_tree_depth(const std::vector<tnode_gpu> &tnodes)
            {
                int max_depth = 0;
                std::vector<std::pair<int, int> > walk; // (node, depth)
                walk.push_back(std::make_pair(0, 1));
                while (!walk.empty())
                {
                    const int n = walk.back().first;
                    const int d = walk.back().second;
                    walk.pop_back();
                    if (d > max_depth)
                        max_depth = d;
                    const tnode_gpu &tn = tnodes[(size_t)n];
                    if (tn.children[0] >= 0)
                        walk.push_back(std::make_pair(tn.children[0], d + 1));
                    if (tn.children[1] >= 0)
                        walk.push_back(std::make_pair(tn.children[1], d + 1));
                }
                return max_depth;
            }

            void gather_end_locked()
            {
                if (g.quarantined)
                    return;
                // Partial uploads also own buffers, even before pool allocation.
                for (gpu_buffer &b : gsess.scene_bufs)
                    b.destroy();
                gsess.item_buf.destroy();
                gsess.near_buf.destroy();
                gsess.result_buf.destroy();
                gsess.readback_buf.destroy();
                if (gsess.pool)
                    g.fn.DestroyDescriptorPool(g.device, gsess.pool, nullptr);
                gsess = gather_session();
            }

            void formfactor_end_locked()
            {
                if (g.quarantined)
                    return;
                // Both slots can still reference the shared scene. Prove all
                // submitted slots finished before releasing either slot.
                VkFence pending[2];
                uint32_t count = 0;
                for (const formfactor_session::slot &slot : ffsess.slots)
                    if (slot.submitted)
                        pending[count++] = slot.fence;
                if (count)
                {
                    const std::string previous = g.error;
                    if (!wait_fences_locked("formfactor_end", count, pending))
                    {
                        if (!previous.empty())
                            g.quarantine_error = previous + "; cleanup: " + g.quarantine_error;
                        return;
                    }
                }
                for (formfactor_session::slot &slot : ffsess.slots)
                {
                    slot.pair_buf.destroy();
                    slot.result_buf.destroy();
                    slot.readback_buf.destroy();
                    if (slot.fence && g.fn.DestroyFence)
                        g.fn.DestroyFence(g.device, slot.fence, nullptr);
                }
                for (gpu_buffer &buffer : ffsess.scene_bufs)
                    buffer.destroy();
                if (ffsess.pool)
                    g.fn.DestroyDescriptorPool(g.device, ffsess.pool, nullptr);
                ffsess = formfactor_session();
            }
        }

        bool gather_begin(const gather_scene &scene,
                          const std::vector<uint32_t> &pvs_words,
                          uint32_t pvs_stride_words,
                          uint32_t max_chunk_items, bool same_scene)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g.quarantined)
                return false;
            // Only the chunk scheduler opts in, between begin/end on a single
            // immutable scene. gather_batch waits for its fence before returning.
            const bool reuse = same_scene && gsess.active && max_chunk_items <= gsess.max_items;
            if (!reuse) gather_end_locked();
            // float normalization is the default and matches the fp64 validation
            // results the environment variable enables fp64 comparison
            const char *fp64_env = std::getenv("SDHLT_GPU_FP64_NORMALIZE");
            const bool float_normalize = !(fp64_env && *fp64_env && *fp64_env != '0');
            // Narrow workgroups can help GPU-heavy scenes. Keep 64 as the
            // default until whole-map comparisons establish a crossover.
            const char *width_env = std::getenv("SDHLT_GPU_GATHER_WG");
            const uint32_t width = width_env && !std::strcmp(width_env, "16") ? 16u
                                 : width_env && !std::strcmp(width_env, "32") ? 32u : 64u;
            if (max_chunk_items == 0 || scene.tnodes.empty() || scene.lightleafs.empty()
                || scene.lights.empty() || pvs_words.empty() || !pvs_stride_words || pvs_words.size() % pvs_stride_words)
            {
                g.error = "gather_begin: empty input";
                return false;
            }

            // The immutable scene was already validated for this session.
            // On later chunks only the visible-leaf tables change.
            int depth = 0;
            if (!reuse)
            {
                depth = tnode_tree_depth(scene.tnodes);
                if (depth > kernel_trace_stack)
                {
                    g.error = "gather_begin: bsp tree depth " + std::to_string(depth)
                        + " exceeds the kernel trace stack (" + std::to_string(kernel_trace_stack) + ")";
                    return false;
                }
                bool single_style = true;
                for (const light_gpu &light : scene.lights)
                {
                    if (light.compact_style != 0)
                    {
                        single_style = false;
                        break;
                    }
                }
                gsess.parallel = float_normalize && single_style && scene.parallel_lights;
                if (!ensure_device_locked() || !ensure_gather_pipeline_locked(float_normalize, depth, single_style,
                                                                               scene.pcf, width, gsess.parallel))
                    return false;
            }

            // per pvs row, the ascending list of lit leaf indices the row can
            // see (the leaf 0 entry obeys sky_lighting_fix); the kernel walks
            // these instead of bit testing every lit leaf per sample
            const size_t rows = pvs_words.size() / pvs_stride_words;
            std::vector<uint32_t> vis_list;
            std::vector<uint32_t> vis_range(rows * 2);
            for (size_t r = 0; r < rows; r++)
            {
                const uint32_t *row_words = &pvs_words[r * pvs_stride_words];
                const uint32_t first = (uint32_t)vis_list.size();
                for (size_t i = 0; i < scene.lightleafs.size(); i++)
                {
                    const int leafnum = scene.lightleafs[i].leafnum;
                    bool visible;
                    if (leafnum == 0)
                        visible = scene.sky_lighting_fix != 0;
                    else
                    {
                        const int bit = leafnum - 1;
                        visible = (row_words[bit >> 5] & (1u << (bit & 31))) != 0;
                    }
                    if (visible)
                        vis_list.push_back((uint32_t)i);
                }
                vis_range[r * 2] = first;
                vis_range[r * 2 + 1] = (uint32_t)vis_list.size() - first;
                if (gsess.parallel)
                {
                    // Prefix entries are per visible leaf, not per light.
                    // Keep the contiguous list of IDs for deep retries.
                    const uint32_t count = vis_range[r * 2 + 1];
                    vis_list.resize(vis_list.size() + count);
                    uint32_t end = 0;
                    for (uint32_t j = 0; j < count; ++j)
                    {
                        const uint32_t leaf = vis_list[first + j];
                        vis_list[first + count + j] = leaf;
                        end += scene.lightleafs[leaf].numlights;
                        vis_list[first + j] = end;
                    }
                    vis_range[r * 2] += count;
                }
            }


            VkPhysicalDeviceProperties dev_props = {};
            g.fn.GetPhysicalDeviceProperties(g.physical, &dev_props);
            const VkDeviceSize max_ssbo = dev_props.limits.maxStorageBufferRange;
            auto fits_ssbo = [&](VkDeviceSize bytes, const char *label) -> bool
            {
                if (bytes <= max_ssbo)
                    return true;
                g.error = std::string("gather_begin: ") + label + " (" + std::to_string(bytes)
                    + " bytes) exceeds maxStorageBufferRange (" + std::to_string(max_ssbo) + " bytes)";
                return false;
            };
            if (!fits_ssbo((VkDeviceSize)vis_list.size() * sizeof(uint32_t), "vis_list")
                || !fits_ssbo((VkDeviceSize)vis_range.size() * sizeof(uint32_t), "vis_range"))
            {
                if (reuse)
                    gather_end_locked();
                return false;
            }

            if (reuse)
            {
                // Geometry, light tables, readback buffers and the descriptor
                // pool stay resident. Only these two PVS bindings change.
                const StorageUpload uploads[] = {
                    {&gsess.scene_bufs[5], vis_list.data(), vis_list.size() * sizeof(uint32_t)},
                    {&gsess.scene_bufs[7], vis_range.data(), vis_range.size() * sizeof(uint32_t)},
                };
                if (!upload_storage_batch_locked(uploads, 2, "gather PVS upload"))
                {
                    gather_end_locked();
                    return false;
                }
                VkDescriptorBufferInfo info[2] = {
                    {gsess.scene_bufs[5].buffer, 0, VK_WHOLE_SIZE},
                    {gsess.scene_bufs[7].buffer, 0, VK_WHOLE_SIZE}
                };
                VkWriteDescriptorSet writes[2] = {};
                for (int i = 0; i < 2; ++i)
                {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = gsess.set;
                    writes[i].dstBinding = i ? 10 : 5;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    writes[i].pBufferInfo = &info[i];
                }
                g.fn.UpdateDescriptorSets(g.device, 2, writes, 0, nullptr);
                return true;
            }

            gsess.max_items = max_chunk_items;
            gsess.max_near = max_chunk_items * 64u + 4096u;
            gsess.num_lightleafs = scene.studio_box_ofs;
            gsess.sky_lighting_fix = scene.sky_lighting_fix;
            gsess.sky_step_match = scene.sky_step_match;
            gsess.indirect_sun = scene.indirect_sun;
            gsess.num_sky_normals = scene.num_sky_normals ? scene.num_sky_normals : (uint32_t)(scene.sky_normals.size() / 4);
            gsess.light_skip = scene.light_skip;

            const VkDeviceSize near_size = 16 + (VkDeviceSize)gsess.max_near * 8;
            const VkDeviceSize results_size =
                (VkDeviceSize)max_chunk_items * sizeof(gather_result_gpu);
            const VkDeviceSize items_size =
                (VkDeviceSize)max_chunk_items * sizeof(work_item_gpu);
            if (!fits_ssbo((VkDeviceSize)scene.tnodes.size() * sizeof(tnode_gpu), "tnodes")
                || !fits_ssbo((VkDeviceSize)scene.lightleafs.size() * sizeof(lightleaf_gpu), "lightleafs")
                || !fits_ssbo((VkDeviceSize)scene.lights.size() * sizeof(light_gpu), "lights")
                || !fits_ssbo((VkDeviceSize)scene.sun_normals.size() * sizeof(float), "sun_normals")
                || !fits_ssbo((VkDeviceSize)scene.sky_normals.size() * sizeof(float), "sky_normals")
                || !fits_ssbo((VkDeviceSize)scene.face_gap.size() * sizeof(float), "face_gap")
                || !fits_ssbo(items_size, "work_items")
                || !fits_ssbo(near_size, "near_pairs")
                || !fits_ssbo(results_size, "results")
                || (gsess.parallel ? max_chunk_items : ((uint64_t)max_chunk_items + width - 1u) / width)
                    > dev_props.limits.maxComputeWorkGroupCount[0])
            {
                if (g.error.empty())
                    g.error = "gather_begin: dispatch exceeds maxComputeWorkGroupCount";
                return false;
            }

            const StorageUpload uploads[] = {
                {&gsess.scene_bufs[0], scene.tnodes.data(), scene.tnodes.size() * sizeof(tnode_gpu)},
                {&gsess.scene_bufs[1], scene.lightleafs.data(), scene.lightleafs.size() * sizeof(lightleaf_gpu)},
                {&gsess.scene_bufs[2], scene.lights.data(), scene.lights.size() * sizeof(light_gpu)},
                {&gsess.scene_bufs[3], scene.sun_normals.data(), scene.sun_normals.size() * sizeof(float)},
                {&gsess.scene_bufs[4], scene.sky_normals.data(), scene.sky_normals.size() * sizeof(float)},
                {&gsess.scene_bufs[5], vis_list.data(), vis_list.size() * sizeof(uint32_t)},
                {&gsess.scene_bufs[6], scene.face_gap.data(), scene.face_gap.size() * sizeof(float)},
                {&gsess.scene_bufs[7], vis_range.data(), vis_range.size() * sizeof(uint32_t)},
            };
            const bool ok = upload_storage_batch_locked(uploads, 8, "gather scene upload")
                && create_host_buffer(gsess.item_buf,
                                      (VkDeviceSize)max_chunk_items * sizeof(work_item_gpu))
                && create_buffer(gsess.near_buf, near_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)
                && create_buffer(gsess.result_buf, results_size,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                && create_buffer(gsess.readback_buf, results_size,
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            if (!ok)
            {
                if (g.error.empty())
                    g.error = "gather_begin: buffer creation failed";
                gather_end_locked();
                return false;
            }

            VkDescriptorPoolSize pool_size = {};
            pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            pool_size.descriptorCount = 11;
            VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dpci.maxSets = 1;
            dpci.poolSizeCount = 1;
            dpci.pPoolSizes = &pool_size;
            if (g.fn.CreateDescriptorPool(g.device, &dpci, nullptr, &gsess.pool) != VK_SUCCESS)
            {
                g.error = "gather_begin: descriptor pool creation failed";
                gather_end_locked();
                return false;
            }
            gsess.pipeline = float_normalize ? g.gather_f32_pipeline : g.gather_pipeline;
            gsess.fallback_variant = (float_normalize && depth > 32) ? pick_gather_variant(depth) : nullptr;
            gsess.pcf = scene.pcf;
            gsess.workgroup_width = width;
            gsess.pipeline_layout = float_normalize ? g.gather_f32_pipeline_layout
                                                    : g.gather_pipeline_layout;
            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = gsess.pool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = float_normalize ? &g.gather_f32_set_layout : &g.gather_set_layout;
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, &gsess.set) != VK_SUCCESS)
            {
                g.error = "gather_begin: descriptor set allocation failed";
                gather_end_locked();
                return false;
            }

            VkDescriptorBufferInfo infos[11];
            VkBuffer bindings[11] = {
                gsess.scene_bufs[0].buffer, gsess.scene_bufs[1].buffer,
                gsess.scene_bufs[2].buffer, gsess.scene_bufs[3].buffer,
                gsess.scene_bufs[4].buffer, gsess.scene_bufs[5].buffer,
                gsess.scene_bufs[6].buffer, gsess.item_buf.buffer,
                gsess.result_buf.buffer, gsess.near_buf.buffer,
                gsess.scene_bufs[7].buffer,
            };
            VkWriteDescriptorSet writes[11] = {};
            for (uint32_t i = 0; i < 11; i++)
            {
                infos[i] = {bindings[i], 0, VK_WHOLE_SIZE};
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = gsess.set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            g.fn.UpdateDescriptorSets(g.device, 11, writes, 0, nullptr);

            gsess.active = true;
            return true;
        }

        bool gather_batch(const work_item_gpu *items, size_t count,
                          std::vector<gather_result_gpu> &results,
                          std::vector<near_pair> &near_pairs,
                          gather_batch_metrics *metrics)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (metrics)
                *metrics = gather_batch_metrics();
            const double prior_sleep = duty_sleep_seconds;
            results.clear();
            near_pairs.clear();
            if (g.quarantined)
                return false;
            if (!gsess.active)
            {
                g.error = "gather_batch: no active gather session";
                return false;
            }
            if (count == 0 || count > gsess.max_items)
            {
                g.error = "gather_batch: bad item count";
                return false;
            }

            std::memcpy(gsess.item_buf.mapped, items, count * sizeof(work_item_gpu));
            std::memset(gsess.near_buf.mapped, 0, 16); // near pair counter + padding

            struct push_params
            {
                uint32_t num_items;
                uint32_t num_lightleafs;
                uint32_t sky_lighting_fix;
                int32_t sky_step_match;
                float indirect_sun;
                uint32_t max_near_pairs;
                uint32_t light_skip_bits;  // the float's bits; this slot was the unused pvs stride
                uint32_t num_sky_normals;
            } push = {
                (uint32_t)count,
                gsess.num_lightleafs,
                gsess.sky_lighting_fix,
                gsess.sky_step_match,
                gsess.indirect_sun,
                gsess.max_near,
                0,
                gsess.num_sky_normals,
            };
            std::memcpy(&push.light_skip_bits, &gsess.light_skip, sizeof(float));
            static_assert(sizeof(push_params) == 32, "must match the glsl Params block");

            const VkDeviceSize results_size = (VkDeviceSize)count * sizeof(gather_result_gpu);

            if (!check_vk_locked("gather_batch [primary]", "vkResetCommandPool",
                                 g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                return false;
            VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (!check_vk_locked("gather_batch [primary]", "vkBeginCommandBuffer",
                                 g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                return false;
            g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, gsess.pipeline);
            g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       gsess.pipeline_layout, 0, 1, &gsess.set, 0, nullptr);
            g.fn.CmdPushConstants(g.command_buffer, gsess.pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            const uint32_t wg_width = gsess.workgroup_width;
            g.fn.CmdDispatch(g.command_buffer, gsess.parallel ? (uint32_t)count :
                             ((uint32_t)count + wg_width - 1u) / wg_width, 1, 1);

            VkMemoryBarrier to_copy = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
            VkBufferCopy region = {0, 0, results_size};
            g.fn.CmdCopyBuffer(g.command_buffer, gsess.result_buf.buffer,
                               gsess.readback_buf.buffer, 1, &region);
            VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
            if (!check_vk_locked("gather_batch [primary]", "vkEndCommandBuffer",
                                 g.fn.EndCommandBuffer(g.command_buffer)))
                return false;

            VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &g.command_buffer;
            if (!check_vk_locked("gather_batch [primary]", "vkResetFences",
                                 g.fn.ResetFences(g.device, 1, &g.fence))
                || !queue_submit_locked("gather_batch [primary]", submit, g.fence)
                || !wait_fences_locked("gather_batch [primary]", 1, &g.fence))
                return false;

            const uint32_t near_count = *(const uint32_t *)gsess.near_buf.mapped;
            if (near_count > gsess.max_near)
            {
                g.error = "gather_batch: near pair buffer overflow";
                return false;
            }
            near_pairs.resize(near_count);
            std::memcpy(near_pairs.data(), (const unsigned char *)gsess.near_buf.mapped + 16,
                        (size_t)near_count * sizeof(near_pair));

            results.resize(count);
            std::memcpy(results.data(), gsess.readback_buf.mapped, (size_t)results_size);

            std::vector<uint32_t> retry_idx;
            for (size_t i = 0; i < count; ++i)
                if ((results[i].pad0 & gather_stack_overflow) != 0u)
                    retry_idx.push_back((uint32_t)i);
            if (!retry_idx.empty())
            {
                if (!gsess.fallback_variant)
                {
                    g.error = "gather_batch: traversal overflow without a deep fallback kernel";
                    return false;
                }
                if (metrics)
                    metrics->deep_retry_items = retry_idx.size();
                if (!ensure_gather_fallback_pipeline_locked(*gsess.fallback_variant, gsess.pcf,
                                                            wg_width,
                                                            g.gather_f32_set_layout, gsess.pipeline_layout,
                                                            metrics))
                    return false;

                std::vector<work_item_gpu> retry_items(retry_idx.size());
                for (size_t k = 0; k < retry_idx.size(); k++)
                {
                    retry_items[k] = items[retry_idx[k]];
                }
                std::memcpy(gsess.item_buf.mapped, retry_items.data(),
                            retry_items.size() * sizeof(work_item_gpu));
                std::memset(gsess.near_buf.mapped, 0, 16);
                push.num_items = (uint32_t)retry_items.size();
                const VkDeviceSize retry_res_size = (VkDeviceSize)retry_items.size() * sizeof(gather_result_gpu);

                if (!check_vk_locked("gather_batch [fallback shader]", "vkResetCommandPool",
                                     g.fn.ResetCommandPool(g.device, g.command_pool, 0))
                    || !check_vk_locked("gather_batch [fallback shader]", "vkBeginCommandBuffer",
                                        g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                    return false;
                g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.gather_f32_fallback_pipeline);
                g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                           gsess.pipeline_layout, 0, 1, &gsess.set, 0, nullptr);
                g.fn.CmdPushConstants(g.command_buffer, gsess.pipeline_layout,
                                      VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
                g.fn.CmdDispatch(g.command_buffer, ((uint32_t)retry_items.size() + wg_width - 1u) / wg_width, 1, 1);
                g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
                VkBufferCopy rregion = {0, 0, retry_res_size};
                g.fn.CmdCopyBuffer(g.command_buffer, gsess.result_buf.buffer,
                                   gsess.readback_buf.buffer, 1, &rregion);
                g.fn.CmdPipelineBarrier(g.command_buffer,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                        VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
                if (!check_vk_locked("gather_batch [fallback shader]", "vkEndCommandBuffer",
                                     g.fn.EndCommandBuffer(g.command_buffer))
                    || !check_vk_locked("gather_batch [fallback shader]", "vkResetFences",
                                        g.fn.ResetFences(g.device, 1, &g.fence))
                    || !queue_submit_locked("gather_batch [fallback shader]", submit, g.fence)
                    || !wait_fences_locked("gather_batch [fallback shader]", 1, &g.fence))
                    return false;
                if (metrics)
                    metrics->deep_variant_depth = gsess.fallback_variant->depth;
                const gather_result_gpu *rptr = (const gather_result_gpu *)gsess.readback_buf.mapped;
                const uint32_t rnear = *(const uint32_t *)gsess.near_buf.mapped;
                const near_pair *rnptr = (const near_pair *)((const unsigned char *)gsess.near_buf.mapped + 16);
                if (const char *error = commit_gather_retry(results, near_pairs, retry_idx,
                                                            rptr, rnptr, rnear, gsess.max_near))
                {
                    g.error = error;
                    return false;
                }
            }
            if (metrics)
                metrics->pacing_seconds = duty_sleep_seconds - prior_sleep;
            return true;
        }

        void gather_end()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            gather_end_locked();
        }

        bool gather_batch(const gather_scene &scene,
                          const std::vector<work_item_gpu> &items,
                          const std::vector<uint32_t> &pvs_words,
                          uint32_t pvs_stride_words,
                          std::vector<gather_result_gpu> &results,
                          std::vector<near_pair> &near_pairs)
        {
            if (!gather_begin(scene, pvs_words, pvs_stride_words, (uint32_t)items.size()))
                return false;
            const bool ok = gather_batch(items.data(), items.size(), results, near_pairs);
            gather_end();
            return ok;
        }

        bool formfactor_begin(const formfactor_scene &scene, uint32_t max_pairs)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g.quarantined)
                return false;
            formfactor_end_locked();
            if (g.quarantined || !ensure_device_locked() || !ensure_ff_pipeline_locked())
                return false;
            if (scene.patches.empty() || max_pairs == 0)
            {
                g.error = "formfactor_begin: empty input";
                return false;
            }

            auto upload = [&](gpu_buffer &buffer, const void *data, size_t size)
            {
                return upload_device_buffer_locked(buffer, data, size,
                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                   "formfactor scene upload");
            };

            const VkDeviceSize pair_size = (VkDeviceSize)max_pairs * sizeof(transfer_pair);
            const VkDeviceSize result_size = (VkDeviceSize)max_pairs * sizeof(float);
            bool ok = upload(ffsess.scene_bufs[0], scene.patches.data(),
                             scene.patches.size() * sizeof(patch_gpu))
                && upload(ffsess.scene_bufs[1], scene.windings.data(),
                          scene.windings.size() * sizeof(float))
                && upload(ffsess.scene_bufs[2], scene.sky_normals.data(),
                          scene.sky_normals.size() * sizeof(float))
                && upload(ffsess.scene_bufs[3], scene.sky_levels.data(),
                          scene.sky_levels.size() * sizeof(int32_t));
            for (formfactor_session::slot &slot : ffsess.slots)
            {
                ok = ok && create_host_buffer(slot.pair_buf, pair_size)
                    && create_buffer(slot.result_buf, result_size,
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                                         | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                    && create_buffer(slot.readback_buf, result_size,
                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                         | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     true);
            }
            if (!ok)
            {
                g.error = "formfactor_begin: buffer creation failed";
                formfactor_end_locked();
                return false;
            }

            VkDescriptorPoolSize pool_size = {};
            pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            pool_size.descriptorCount = 12;
            VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dpci.maxSets = 2;
            dpci.poolSizeCount = 1;
            dpci.pPoolSizes = &pool_size;
            if (g.fn.CreateDescriptorPool(g.device, &dpci, nullptr, &ffsess.pool) != VK_SUCCESS)
            {
                g.error = "formfactor_begin: descriptor pool creation failed";
                formfactor_end_locked();
                return false;
            }

            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = ffsess.pool;
            dsai.descriptorSetCount = 2;
            VkDescriptorSetLayout set_layouts[2] = {g.ff_set_layout, g.ff_set_layout};
            dsai.pSetLayouts = set_layouts;
            VkDescriptorSet sets[2] = {};
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, sets) != VK_SUCCESS)
            {
                g.error = "formfactor_begin: descriptor set allocation failed";
                formfactor_end_locked();
                return false;
            }

            VkCommandBufferAllocateInfo cbai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            cbai.commandPool = g.command_pool;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 2;
            VkCommandBuffer command_buffers[2] = {};
            if (g.fn.AllocateCommandBuffers(g.device, &cbai, command_buffers) != VK_SUCCESS)
            {
                g.error = "formfactor_begin: command buffer allocation failed";
                formfactor_end_locked();
                return false;
            }
            VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            for (int slot_index = 0; slot_index < 2; slot_index++)
            {
                formfactor_session::slot &slot = ffsess.slots[slot_index];
                slot.set = sets[slot_index];
                slot.command_buffer = command_buffers[slot_index];
                if (g.fn.CreateFence(g.device, &fci, nullptr, &slot.fence) != VK_SUCCESS)
                {
                    g.error = "formfactor_begin: fence creation failed";
                    formfactor_end_locked();
                    return false;
                }

                VkDescriptorBufferInfo infos[6];
                VkBuffer bindings[6] = {
                    ffsess.scene_bufs[0].buffer, ffsess.scene_bufs[1].buffer,
                    ffsess.scene_bufs[2].buffer, ffsess.scene_bufs[3].buffer,
                    slot.pair_buf.buffer, slot.result_buf.buffer,
                };
                VkWriteDescriptorSet writes[6] = {};
                for (uint32_t i = 0; i < 6; i++)
                {
                    infos[i] = {bindings[i], 0, VK_WHOLE_SIZE};
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = slot.set;
                    writes[i].dstBinding = i;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    writes[i].pBufferInfo = &infos[i];
                }
                g.fn.UpdateDescriptorSets(g.device, 6, writes, 0, nullptr);
            }
            ffsess.max_pairs = max_pairs;
            ffsess.active = true;
            return true;
        }

        bool formfactor_submit(const transfer_pair *pairs, size_t pair_count,
                               uint32_t slot_index)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g.quarantined)
                return false;
            if (!ffsess.active)
            {
                g.error = "formfactor_submit: no active form factor session";
                return false;
            }
            if (slot_index >= 2 || !pairs || pair_count == 0 || pair_count > ffsess.max_pairs)
            {
                g.error = "formfactor_submit: bad pair count or slot";
                return false;
            }
            formfactor_session::slot &slot = ffsess.slots[slot_index];
            if (slot.submitted)
            {
                g.error = "formfactor_submit: slot is still in flight";
                return false;
            }

            std::memcpy(slot.pair_buf.mapped, pairs, pair_count * sizeof(transfer_pair));
            const uint32_t count = (uint32_t)pair_count;
            const VkDeviceSize out_size = (VkDeviceSize)pair_count * sizeof(float);

            if (g.fn.ResetCommandBuffer && !check_vk_locked("formfactor_submit", "vkResetCommandBuffer",
                    g.fn.ResetCommandBuffer(slot.command_buffer, 0)))
                return false;
            VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (!check_vk_locked("formfactor_submit", "vkBeginCommandBuffer",
                    g.fn.BeginCommandBuffer(slot.command_buffer, &cbbi)))
            {
                return false;
            }
            g.fn.CmdBindPipeline(slot.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.ff_pipeline);
            g.fn.CmdBindDescriptorSets(slot.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       g.ff_pipeline_layout, 0, 1, &slot.set, 0, nullptr);
            g.fn.CmdPushConstants(slot.command_buffer, g.ff_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &count);
            g.fn.CmdDispatch(slot.command_buffer, (count + 63) / 64, 1, 1);

            VkMemoryBarrier to_copy = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            g.fn.CmdPipelineBarrier(slot.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
            VkBufferCopy region = {0, 0, out_size};
            g.fn.CmdCopyBuffer(slot.command_buffer, slot.result_buf.buffer,
                               slot.readback_buf.buffer, 1, &region);
            VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g.fn.CmdPipelineBarrier(slot.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
            if (!check_vk_locked("formfactor_submit", "vkEndCommandBuffer",
                    g.fn.EndCommandBuffer(slot.command_buffer)))
            {
                return false;
            }

            if (!check_vk_locked("formfactor_submit", "vkResetFences",
                    g.fn.ResetFences(g.device, 1, &slot.fence)))
                return false;
            VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &slot.command_buffer;
            if (!queue_submit_locked("formfactor_submit", submit, slot.fence))
                return false;
            // No second slot may enter the queue before the first one has
            // been accounted for. Collection still owns the result buffer.
            if (duty.limited() && !wait_fences_locked("formfactor_submit", 1, &slot.fence))
                return false;
            slot.pair_count = count;
            slot.submitted = true;
            return true;
        }

        bool formfactor_collect(uint32_t slot_index, std::vector<float> &trans)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            trans.clear();
            if (g.quarantined)
                return false;
            if (!ffsess.active || slot_index >= 2)
            {
                g.error = "formfactor_collect: no active session or bad slot";
                return false;
            }
            formfactor_session::slot &slot = ffsess.slots[slot_index];
            if (!slot.submitted)
            {
                g.error = "formfactor_collect: slot is not in flight";
                return false;
            }
            if (!wait_fences_locked("formfactor_collect", 1, &slot.fence))
                return false;
            trans.resize(slot.pair_count);
            std::memcpy(trans.data(), slot.readback_buf.mapped,
                        (size_t)slot.pair_count * sizeof(float));
            slot.submitted = false;
            return true;
        }

        bool formfactor_batch(const transfer_pair *pairs, size_t pair_count,
                              std::vector<float> &trans)
        {
            if (!formfactor_submit(pairs, pair_count, 0))
                return false;
            return formfactor_collect(0, trans);
        }

        void formfactor_end()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            formfactor_end_locked();
        }

        bool formfactor_batch(const formfactor_scene &scene,
                              const std::vector<transfer_pair> &pairs,
                              std::vector<float> &trans)
        {
            if (!formfactor_begin(scene, (uint32_t)pairs.size()))
                return false;
            const bool ok = formfactor_batch(pairs.data(), pairs.size(), trans);
            formfactor_end();
            return ok;
        }

        bool bounce_batch(const std::vector<bounce_patch> &patches,
                          const std::vector<uint32_t> &row_offsets,
                          const std::vector<uint32_t> &emitters,
                          const std::vector<float> &factors,
                          std::vector<bounce_result> &results,
                          uint32_t iterations, float epsilon, uint32_t &completed)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            completed = 0;
            results.clear();
            if (g.quarantined)
                return false;
            if (!iterations || patches.empty() || row_offsets.size() != patches.size() + 1
                || emitters.size() != factors.size()
                || patches.size() > UINT32_MAX || emitters.size() > UINT32_MAX)
            {
                g.error = "bounce_batch: invalid CSR input";
                return false;
            }
            if (!ensure_device_locked() || !ensure_bounce_pipeline_locked())
                return false;

            VkPhysicalDeviceProperties properties = {};
            g.fn.GetPhysicalDeviceProperties(g.physical, &properties);
            const size_t max_bytes = properties.limits.maxStorageBufferRange;
            if (patches.size() > max_bytes / sizeof(bounce_patch)
                || emitters.size() > max_bytes / sizeof(uint32_t)
                || (patches.size() + 63) / 64 > properties.limits.maxComputeWorkGroupCount[0])
            {
                g.error = "bounce_batch: scene exceeds device limits";
                return false;
            }
            gpu_buffer patch_buf, offset_buf, emitter_buf, factor_buf;
            gpu_buffer result_buf, readback_buf;
            auto destroy_buffers = [&]()
            {
                patch_buf.destroy();
                offset_buf.destroy();
                emitter_buf.destroy();
                factor_buf.destroy();
                result_buf.destroy();
                readback_buf.destroy();
            };
            auto upload = [&](gpu_buffer &buffer, const void *data, size_t size)
            {
                return upload_device_buffer_locked(buffer, data, size,
                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                   "bounce scene upload");
            };

            const VkDeviceSize result_size =
                (VkDeviceSize)patches.size() * sizeof(bounce_result);
            if (!upload(patch_buf, patches.data(), patches.size() * sizeof(bounce_patch))
                || !upload(offset_buf, row_offsets.data(),
                           row_offsets.size() * sizeof(uint32_t))
                || !upload(emitter_buf, emitters.data(),
                           emitters.size() * sizeof(uint32_t))
                || !upload(factor_buf, factors.data(), factors.size() * sizeof(float))
                || !create_buffer(result_buf, result_size * (iterations > 1 ? 2u : 1u),
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                                      | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                || !create_buffer(readback_buf, result_size,
                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                      | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  true))
            {
                destroy_buffers();
                return false;
            }

            if (!check_vk_locked("bounce_batch", "vkResetDescriptorPool",
                    g.fn.ResetDescriptorPool(g.device, g.descriptor_pool, 0)))
            {
                destroy_buffers();
                return false;
            }
            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = g.descriptor_pool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &g.bounce_set_layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, &set) != VK_SUCCESS)
            {
                g.error = "bounce_batch: descriptor set allocation failed";
                destroy_buffers();
                return false;
            }

            VkBuffer bindings[5] = {patch_buf.buffer, offset_buf.buffer, emitter_buf.buffer,
                                    factor_buf.buffer, result_buf.buffer};
            VkDescriptorBufferInfo infos[5] = {};
            VkWriteDescriptorSet writes[5] = {};
            for (uint32_t i = 0; i < 5; i++)
            {
                infos[i] = {bindings[i], 0, VK_WHOLE_SIZE};
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            g.fn.UpdateDescriptorSets(g.device, 5, writes, 0, nullptr);

            // Keep the graph and both light buffers on the device. One
            // submission per iteration bounds watchdog exposure on older GPUs.
            auto dispatch = [&](uint32_t iteration, bool read_back)
            {
                if (!check_vk_locked("bounce_batch", "vkResetCommandPool",
                        g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                    return false;
                VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                if (!check_vk_locked("bounce_batch", "vkBeginCommandBuffer",
                        g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                {
                    return false;
                }
                g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                     g.bounce_pipeline);
                g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                           g.bounce_pipeline_layout, 0, 1, &set, 0, nullptr);
                const uint32_t count = (uint32_t)patches.size();
                const uint32_t params[] = {count, iteration};
                g.fn.CmdPushConstants(g.command_buffer, g.bounce_pipeline_layout,
                                      VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
                g.fn.CmdDispatch(g.command_buffer, (count + 63) / 64, 1, 1);

                VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
                g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        0, 1, &barrier, 0, nullptr, 0, nullptr);
                if (read_back)
                {
                    VkBufferCopy region = {(iteration & 1u) * result_size, 0, result_size};
                    g.fn.CmdCopyBuffer(g.command_buffer, result_buf.buffer, readback_buf.buffer,
                                       1, &region);
                    VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                    g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                            VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host,
                                            0, nullptr, 0, nullptr);
                }
                if (!check_vk_locked("bounce_batch", "vkEndCommandBuffer",
                        g.fn.EndCommandBuffer(g.command_buffer)))
                {
                    return false;
                }

                if (!check_vk_locked("bounce_batch", "vkResetFences",
                        g.fn.ResetFences(g.device, 1, &g.fence)))
                    return false;
                VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &g.command_buffer;
                if (!queue_submit_locked("bounce_batch", submit, g.fence) ||
                    !wait_fences_locked("bounce_batch", 1, &g.fence))
                    return false;

                return true;
            };

            for (uint32_t iteration = 0; iteration < iterations; ++iteration)
            {
                const bool read_back = epsilon >= 0 || iteration + 1 == iterations;
                if (!dispatch(iteration, read_back))
                {
                    destroy_buffers();
                    return false;
                }
                if (!read_back)
                    continue;
                results.resize(patches.size());
                std::memcpy(results.data(), readback_buf.mapped, (size_t)result_size);
                float peak = 0;
                for (const auto &r : results)
                {
                    if (!std::isfinite(r.total[0]) || !std::isfinite(r.total[1])
                        || !std::isfinite(r.total[2]) || !std::isfinite(r.pad))
                    {
                        g.error = "bounce_batch: non-finite patch energy";
                        destroy_buffers();
                        return false;
                    }
                    if (r.pad > peak)
                        peak = r.pad;
                }
                completed = iteration + 1;
                if (peak <= epsilon)
                    break;
            }
            destroy_buffers();
            return true;
        }

        namespace
        {
            struct ao_session
            {
                bool active = false;
                VkQueryPool timestamps = VK_NULL_HANDLE;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                VkDescriptorSet set = VK_NULL_HANDLE;
                gpu_buffer tnode_buf, normal_buf, sample_buf, out_buf, readback_buf, geometry_buf;
                uint32_t studio_box_ofs = 0;
                uint32_t max_samples = 0;
                uint32_t num_normals = 0;
            };
            ao_session aosess;

            bool ensure_ao_pipeline_locked(size_t directions)
            {
                const bool parallel = ao_parallel_rays(directions);
                if (g.ao_pipeline)
                {
                    if (g.ao_parallel != parallel)
                    {
                        g.error = "ao_begin: AO kernel changed within one map";
                        return false;
                    }
                    return true;
                }
                g.ao_parallel = parallel;
                return ensure_descriptor_pool_locked()
                    && create_compute_pipeline(g.ao_parallel ? g_ao_parallel_spirv : g_ao_spirv,
                                               g.ao_parallel ? g_ao_parallel_spirv_size : g_ao_spirv_size, 5, 28,
                                               "ao", g.ao_set_layout,
                                               g.ao_pipeline_layout, g.ao_pipeline);
            }

            void ao_end_locked()
            {
                if (g.quarantined)
                    return;
                aosess.tnode_buf.destroy();
                aosess.geometry_buf.destroy();
                aosess.studio_box_ofs = 0;
                aosess.normal_buf.destroy();
                aosess.sample_buf.destroy();
                aosess.out_buf.destroy();
                aosess.readback_buf.destroy();
                if (aosess.timestamps)
                {
                    g.fn.DestroyQueryPool(g.device, aosess.timestamps, nullptr);
                    aosess.timestamps = VK_NULL_HANDLE;
                }
                if (aosess.pool)
                {
                    g.fn.DestroyDescriptorPool(g.device, aosess.pool, nullptr);
                    aosess.pool = VK_NULL_HANDLE;
                }
                aosess.set = VK_NULL_HANDLE;
                aosess.max_samples = 0;
                aosess.num_normals = 0;
                aosess.active = false;
            }
        }

        bool ao_parallel_rays(size_t directions)
        {
            // The shared array in ao.comp covers up to AO level 5. For
            // smaller hemispheres a lane per sample avoids three barriers.
            const char *policy = std::getenv("SDHLT_GPU_PARALLEL_AO");
            return directions <= 1026 && (policy && *policy ? *policy == '1' : directions >= 66);
        }

        // The six axial receivers share exact cosine weights for the whole
        // map. Store the positive hemisphere in the original ray order. Each
        // header is (first vec4, count, sum, unused) after the original table.
        static std::vector<float> axial_ao_tables(const std::vector<float> &normals)
        {
            std::vector<float> table = normals;
            table.resize(normals.size() + 6 * 4);
            for (int face = 0; face < 6; ++face)
            {
                const size_t header = normals.size() + face * 4;
                const size_t start = table.size() / 4;
                float total = 0;
                for (size_t i = 0; i < normals.size(); i += 4)
                {
                    const float d = normals[i + face / 2] * ((face & 1) ? -1.0f : 1.0f);
                    if (d <= 0.00001f) continue; // NORMAL_EPSILON in trace_lib.glsl
                    table.insert(table.end(), &normals[i], &normals[i+3]);
                    table.push_back(d * normals[i+3]);
                    total += table.back();
                }
                table[header] = (float)start;
                table[header+1] = (float)(table.size() / 4 - start);
                table[header+2] = total;
            }
            return table;
        }

        bool ao_begin(const gather_scene &scene, bool use_models,
                      const std::vector<float> &ao_normals,
                      uint32_t max_samples)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g.quarantined)
                return false;
            ao_end_locked();
            if (!ensure_device_locked() || !ensure_ao_pipeline_locked(ao_normals.size() / 4))
                return false;
            const auto &tnodes = scene.tnodes;
            if (tnodes.empty() || ao_normals.empty() || ao_normals.size() % 4 || max_samples == 0)
            {
                g.error = "ao_begin: empty input";
                return false;
            }
            const VkDeviceSize sample_size = (VkDeviceSize)max_samples * sizeof(ao_sample);
            const VkDeviceSize out_size = (VkDeviceSize)max_samples * sizeof(float);
            const auto axial = g.ao_parallel ? axial_ao_tables(ao_normals) : std::vector<float>{};
            const auto &directions = g.ao_parallel ? axial : ao_normals;
            // Offsets in the packed BVH are absolute. Keep the original prefix and
            // bind the same layout as gather.comp for the lifetime of the AO pass.
            aosess.studio_box_ofs = use_models ? scene.studio_box_ofs : 0;
            const size_t geometry_size = aosess.studio_box_ofs ? scene.face_gap.size() * sizeof(float) : 0;
            VkPhysicalDeviceProperties ao_props = {};
            g.fn.GetPhysicalDeviceProperties(g.physical, &ao_props);
            const VkDeviceSize ao_max_ssbo = ao_props.limits.maxStorageBufferRange;
            if ((VkDeviceSize)geometry_size > ao_max_ssbo
                || (VkDeviceSize)tnodes.size() * sizeof(tnode_gpu) > ao_max_ssbo
                || (VkDeviceSize)directions.size() * sizeof(float) > ao_max_ssbo
                || sample_size > ao_max_ssbo
                || out_size > ao_max_ssbo
                || (g.ao_parallel ? max_samples : ((uint64_t)max_samples + 63u) / 64u) > ao_props.limits.maxComputeWorkGroupCount[0])
            {
                g.error = "ao_begin: scene exceeds device storage buffer or workgroup limits";
                return false;
            }
            // ExportStudioBVH emits each tree in preorder. AO visits the same
            // tree for hundreds of directions per point. In its private copy,
            // replace internal left-child links (always i+1) with escape links
            // to the first node following the subtree. No traversal stack or
            // changes to the gather buffers are required. Leaves stay intact.
            std::vector<float> ao_geometry;
            if (geometry_size)
            {
                ao_geometry = scene.face_gap;
                auto word = [&](size_t i) {
                    uint32_t v;
                    std::memcpy(&v, &ao_geometry[i], sizeof(v));
                    return v;
                };
                const size_t nodes = word(aosess.studio_box_ofs + 1u);
                const size_t tris = word(aosess.studio_box_ofs + 2u);
                if (nodes > tris || tris > ao_geometry.size() || (tris - nodes) % 8u)
                {
                    g.error = "ao_begin: invalid packed BVH offsets";
                    return false;
                }
                const size_t count = (tris - nodes) / 8u;
                for (size_t i = count; i-- > 0; )
                {
                    const size_t at = nodes + 8u * i + 6u;
                    const uint32_t left = word(at);
                    if (left & 0x80000000u) continue;
                    const uint32_t right = word(at + 1u);
                    if (left != i + 1u || right <= left || right >= count)
                    {
                        g.error = "ao_begin: invalid packed BVH order";
                        return false;
                    }
                    const uint32_t link = word(nodes + right * 8u + 6u);
                    const uint32_t escape = (link & 0x80000000u) ? right + 1u : link;
                    std::memcpy(&ao_geometry[at], &escape, sizeof(escape));
                }
            }
            bool ok = upload_device_buffer_locked(aosess.geometry_buf, ao_geometry.data(),
                                                  geometry_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                  "ao_begin geometry")
                && upload_device_buffer_locked(aosess.tnode_buf, tnodes.data(),
                                                  tnodes.size() * sizeof(tnode_gpu),
                                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                  "ao_begin tnodes")
                && upload_device_buffer_locked(aosess.normal_buf, directions.data(),
                                               directions.size() * sizeof(float),
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                               "ao_begin normals")
                && create_host_buffer(aosess.sample_buf, sample_size)
                && create_buffer(aosess.out_buf, out_size,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false)
                && create_buffer(aosess.readback_buf, out_size,
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                 | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            if (!ok)
            {
                ao_end_locked();
                return false;
            }
            VkDescriptorPoolSize pool_size = {};
            pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            pool_size.descriptorCount = 5;
            VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            dpci.maxSets = 1;
            dpci.poolSizeCount = 1;
            dpci.pPoolSizes = &pool_size;
            if (g.fn.CreateDescriptorPool(g.device, &dpci, nullptr, &aosess.pool) != VK_SUCCESS)
            {
                g.error = "ao_begin: descriptor pool creation failed";
                ao_end_locked();
                return false;
            }
            VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            dsai.descriptorPool = aosess.pool;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &g.ao_set_layout;
            if (g.fn.AllocateDescriptorSets(g.device, &dsai, &aosess.set) != VK_SUCCESS)
            {
                g.error = "ao_begin: descriptor set allocation failed";
                ao_end_locked();
                return false;
            }
            VkDescriptorBufferInfo infos[5] = {
                {aosess.tnode_buf.buffer, 0, VK_WHOLE_SIZE},
                {aosess.normal_buf.buffer, 0, VK_WHOLE_SIZE},
                {aosess.sample_buf.buffer, 0, VK_WHOLE_SIZE},
                {aosess.out_buf.buffer, 0, VK_WHOLE_SIZE},
                {aosess.geometry_buf.buffer, 0, VK_WHOLE_SIZE},
            };
            VkWriteDescriptorSet writes[5] = {};
            for (uint32_t i = 0; i < 5; i++)
            {
                writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[i].dstSet = aosess.set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            g.fn.UpdateDescriptorSets(g.device, 5, writes, 0, nullptr);
            aosess.max_samples = max_samples;
            aosess.num_normals = (uint32_t)(ao_normals.size() / 4);
            // Only AO uses these optional Vulkan 1.0 timestamps. Its commands
            // are synchronous, so neither query is reused before its fence.
            const char *timing = std::getenv("SDHLT_GPU_TIMESTAMPS");
            if (duty.limited() && g.timestamp_bits && g.timestamp_period > 0 &&
                g.fn.CreateQueryPool && g.fn.DestroyQueryPool && g.fn.CmdResetQueryPool &&
                g.fn.CmdWriteTimestamp && g.fn.GetQueryPoolResults && !(timing && *timing == '0'))
            {
                VkQueryPoolCreateInfo info = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
                info.queryType = VK_QUERY_TYPE_TIMESTAMP;
                info.queryCount = 2;
                VkQueryPool pool = VK_NULL_HANDLE;
                if (g.fn.CreateQueryPool(g.device, &info, nullptr, &pool) == VK_SUCCESS)
                    aosess.timestamps = pool;
            }
            aosess.active = true;
            return true;
        }

        bool ao_run(const ao_sample *samples, size_t count, bool trace_models,
                    float ao_scale, float ao_gain, float ao_opacity, float ao_minweight,
                    std::vector<float> &alphas)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            alphas.clear();
            if (g.quarantined)
                return false;
            if (!aosess.active || count == 0 || count > aosess.max_samples)
            {
                g.error = "ao_run: invalid session or count";
                return false;
            }
            struct ao_push
            {
                uint32_t num_samples;
                uint32_t num_normals;
                float ao_scale;
                float ao_gain;
                float ao_opacity;
                float ao_minweight;
                uint32_t studio_box_ofs;
            } push = {
                (uint32_t)count,
                aosess.num_normals,
                ao_scale,
                ao_gain,
                ao_opacity,
                ao_minweight,
                trace_models ? aosess.studio_box_ofs : 0u,
            };
            static_assert(sizeof(ao_push) == 28, "must match ao.comp Params");

            const VkDeviceSize out_size = (VkDeviceSize)count * sizeof(float);
            std::memcpy(aosess.sample_buf.mapped, samples, count * sizeof(ao_sample));

            if (!check_vk_locked("ao_run", "vkResetCommandPool",
                    g.fn.ResetCommandPool(g.device, g.command_pool, 0)))
                return false;
            VkCommandBufferBeginInfo cbbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (!check_vk_locked("ao_run", "vkBeginCommandBuffer",
                    g.fn.BeginCommandBuffer(g.command_buffer, &cbbi)))
                return false;
            if (aosess.timestamps)
            {
                g.fn.CmdResetQueryPool(g.command_buffer, aosess.timestamps, 0, 2);
                g.fn.CmdWriteTimestamp(g.command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, aosess.timestamps, 0);
            }
            g.fn.CmdBindPipeline(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, g.ao_pipeline);
            g.fn.CmdBindDescriptorSets(g.command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       g.ao_pipeline_layout, 0, 1, &aosess.set, 0, nullptr);
            g.fn.CmdPushConstants(g.command_buffer, g.ao_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            g.fn.CmdDispatch(g.command_buffer, g.ao_parallel ? (uint32_t)count : ((uint32_t)count + 63) / 64, 1, 1);

            VkMemoryBarrier to_copy = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy, 0, nullptr, 0, nullptr);
            VkBufferCopy region = {0, 0, out_size};
            g.fn.CmdCopyBuffer(g.command_buffer, aosess.out_buf.buffer, aosess.readback_buf.buffer, 1, &region);
            VkMemoryBarrier to_host = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g.fn.CmdPipelineBarrier(g.command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, nullptr, 0, nullptr);
            if (aosess.timestamps)
                g.fn.CmdWriteTimestamp(g.command_buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, aosess.timestamps, 1);
            if (!check_vk_locked("ao_run", "vkEndCommandBuffer",
                    g.fn.EndCommandBuffer(g.command_buffer)))
                return false;

            if (!check_vk_locked("ao_run", "vkResetFences",
                    g.fn.ResetFences(g.device, 1, &g.fence)))
                return false;
            VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &g.command_buffer;
            if (!queue_submit_locked("ao_run", submit, g.fence) ||
                !wait_fences_locked("ao_run", 1, &g.fence, aosess.timestamps))
                return false;
            alphas.resize(count);
            std::memcpy(alphas.data(), aosess.readback_buf.mapped, (size_t)out_size);
            return true;
        }

        void ao_end()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            ao_end_locked();
        }
    }
}
