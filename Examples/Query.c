#include "Common.h"

static SDL_GPUGraphicsPipeline* ScenePipeline;
static SDL_GPUBuffer* SceneVertexBuffer;
static SDL_GPUBuffer* SceneIndexBuffer;
static SDL_GPUTexture* SceneDepthTexture;

static float Time;
static float SceneWidth, SceneHeight;

typedef struct QueryInfo
{
	SDL_GPUBuffer* timestampBuffer;
	SDL_GPUFence *fence;
	SDL_GPUTransferBuffer *transferBuffer;
} QueryInfo;

// Assuming that we get limited by frames in flight.
#define QUERY_INFO_COUNT 3
static QueryInfo QueryInfos[QUERY_INFO_COUNT];
static int QueryIndex = 0;
static int PendingQueryIndex = 0;
static int PendingQueryFrame = 0;

static float TimestampFrequency;

static int Init(Context* context)
{
    int result = CommonInit(context, 0);
    if (result < 0)
    {
        return result;
    }

	SDL_zeroa(QueryInfos);
	// FIXME: what if this returns 0?
	TimestampFrequency = SDL_GetGPUTimestampFrequency(context->Device);
	SDL_Log("Timestamp frequency: %f", TimestampFrequency);

    {
        SDL_GPUShader* sceneVertexShader = LoadShader(context->Device, "PositionColorTransform.vert", 0, 1, 0, 0);
        if (sceneVertexShader == NULL)
        {
			SDL_Log("Failed to create 'PositionColorTransform' vertex shader!");
			return -1;
        }

		SDL_GPUShader* sceneFragmentShader = LoadShader(context->Device, "SolidColorDepth.frag", 0, 1, 0, 0);
		if (sceneFragmentShader == NULL)
		{
			SDL_Log("Failed to create 'SolidColorDepth' fragment shader!");
			return -1;
		}

		SDL_GPUGraphicsPipelineCreateInfo pipelineCreateInfo = {
			.target_info = {
				.num_color_targets = 1,
				.color_target_descriptions = (SDL_GPUColorTargetDescription[]){{
					.format = SDL_GetGPUSwapchainTextureFormat(context->Device, context->Window)
				}},
				.has_depth_stencil_target = true,
				.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D16_UNORM
			},
			.depth_stencil_state = (SDL_GPUDepthStencilState){
				.enable_depth_test = true,
				.enable_depth_write = true,
				.enable_stencil_test = false,
				.compare_op = SDL_GPU_COMPAREOP_LESS,
				.write_mask = 0xFF
			},
			.rasterizer_state = (SDL_GPURasterizerState){
				.cull_mode = SDL_GPU_CULLMODE_NONE,
				.fill_mode = SDL_GPU_FILLMODE_FILL,
				.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE
			},
			.vertex_input_state = (SDL_GPUVertexInputState){
				.num_vertex_buffers = 1,
				.vertex_buffer_descriptions = (SDL_GPUVertexBufferDescription[]){{
					.slot = 0,
					.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
					.instance_step_rate = 0,
					.pitch = sizeof(PositionColorVertex)
				}},
				.num_vertex_attributes = 2,
				.vertex_attributes = (SDL_GPUVertexAttribute[]){{
					.buffer_slot = 0,
					.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
					.location = 0,
					.offset = 0
				}, {
					.buffer_slot = 0,
					.format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
					.location = 1,
					.offset = sizeof(float) * 3
				}}
			},
			.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
			.vertex_shader = sceneVertexShader,
			.fragment_shader = sceneFragmentShader
		};

        ScenePipeline = SDL_CreateGPUGraphicsPipeline(context->Device, &pipelineCreateInfo);
        if (ScenePipeline == NULL)
		{
			SDL_Log("Failed to create Scene pipeline!");
			return -1;
		}

        SDL_ReleaseGPUShader(context->Device, sceneVertexShader);
		SDL_ReleaseGPUShader(context->Device, sceneFragmentShader);
    }

	// Create the Scene Textures
	{
		// Make them smaller so pixels stand out more
		int w, h;
		SDL_GetWindowSizeInPixels(context->Window, &w, &h);
		SceneWidth = w;
		SceneHeight = h;

		SceneDepthTexture = SDL_CreateGPUTexture(
			context->Device,
			&(SDL_GPUTextureCreateInfo) {
				.type = SDL_GPU_TEXTURETYPE_2D,
				.width = SceneWidth,
				.height = SceneHeight,
				.layer_count_or_depth = 1,
				.num_levels = 1,
				.sample_count = SDL_GPU_SAMPLECOUNT_1,
				.format = SDL_GPU_TEXTUREFORMAT_D16_UNORM,
				.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET
			}
		);
	}

    // Create & Upload Buffers
	{
		SceneVertexBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_VERTEX,
				.size = sizeof(PositionColorVertex) * 24
			}
		);

		SceneIndexBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_INDEX,
				.size = sizeof(Uint16) * 36
			}
		);

		for (Uint32 i = 0; i < QUERY_INFO_COUNT; i += 1) {
			QueryInfos[i].timestampBuffer = SDL_CreateGPUBuffer(
				context->Device,
				&(SDL_GPUBufferCreateInfo) {
					.usage = SDL_GPU_BUFFERUSAGE_QUERY,
					.size = 16
				});

			QueryInfos[i].transferBuffer = SDL_CreateGPUTransferBuffer(
				context->Device,
				&(SDL_GPUTransferBufferCreateInfo){
					.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
					.size = 16
				}
			);
		}

		SDL_GPUTransferBuffer* bufferTransferBuffer = SDL_CreateGPUTransferBuffer(
			context->Device,
			&(SDL_GPUTransferBufferCreateInfo) {
				.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
				.size = (sizeof(PositionColorVertex) * 24) + (sizeof(Uint16) * 36)
			}
		);

		PositionColorVertex* transferData = SDL_MapGPUTransferBuffer(
			context->Device,
			bufferTransferBuffer,
			false
		);

		transferData[0] = (PositionColorVertex) { -10, -10, -10, 255, 0, 0, 255 };
		transferData[1] = (PositionColorVertex) { 10, -10, -10, 255, 0, 0, 255 };
		transferData[2] = (PositionColorVertex) { 10, 10, -10, 255, 0, 0, 255 };
		transferData[3] = (PositionColorVertex) { -10, 10, -10, 255, 0, 0, 255 };

		transferData[4] = (PositionColorVertex) { -10, -10, 10, 255, 255, 0, 255 };
		transferData[5] = (PositionColorVertex) { 10, -10, 10, 255, 255, 0, 255 };
		transferData[6] = (PositionColorVertex) { 10, 10, 10, 255, 255, 0, 255 };
		transferData[7] = (PositionColorVertex) { -10, 10, 10, 255, 255, 0, 255 };

		transferData[8] = (PositionColorVertex) { -10, -10, -10, 255, 0, 255, 255 };
		transferData[9] = (PositionColorVertex) { -10, 10, -10, 255, 0, 255, 255 };
		transferData[10] = (PositionColorVertex) { -10, 10, 10, 255, 0, 255, 255 };
		transferData[11] = (PositionColorVertex) { -10, -10, 10, 255, 0, 255, 255 };

		transferData[12] = (PositionColorVertex) { 10, -10, -10, 0, 255, 0, 255 };
		transferData[13] = (PositionColorVertex) { 10, 10, -10, 0, 255, 0, 255 };
		transferData[14] = (PositionColorVertex) { 10, 10, 10, 0, 255, 0, 255 };
		transferData[15] = (PositionColorVertex) { 10, -10, 10, 0, 255, 0, 255 };

		transferData[16] = (PositionColorVertex) { -10, -10, -10, 0, 255, 255, 255 };
		transferData[17] = (PositionColorVertex) { -10, -10, 10, 0, 255, 255, 255 };
		transferData[18] = (PositionColorVertex) { 10, -10, 10, 0, 255, 255, 255 };
		transferData[19] = (PositionColorVertex) { 10, -10, -10, 0, 255, 255, 255 };

		transferData[20] = (PositionColorVertex) { -10, 10, -10, 0, 0, 255, 255 };
		transferData[21] = (PositionColorVertex) { -10, 10, 10, 0, 0, 255, 255 };
		transferData[22] = (PositionColorVertex) { 10, 10, 10, 0, 0, 255, 255 };
		transferData[23] = (PositionColorVertex) { 10, 10, -10, 0, 0, 255, 255 };

		Uint16* indexData = (Uint16*) &transferData[24];
		Uint16 indices[] = {
			0, 1, 2, 0, 2, 3,
			4, 5, 6, 4, 6, 7,
			8, 9, 10, 8, 10, 11,
			12, 13, 14, 12, 14, 15,
			16, 17, 18, 16, 18, 19,
			20, 21, 22, 20, 22, 23
		};
		SDL_memcpy(indexData, indices, sizeof(indices));

		SDL_UnmapGPUTransferBuffer(context->Device, bufferTransferBuffer);

		// Upload the transfer data to the GPU buffers
		SDL_GPUCommandBuffer* uploadCmdBuf = SDL_AcquireGPUCommandBuffer(context->Device);
		SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmdBuf);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = 0
			},
			&(SDL_GPUBufferRegion) {
				.buffer = SceneVertexBuffer,
				.offset = 0,
				.size = sizeof(PositionColorVertex) * 24
			},
			false
		);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = sizeof(PositionColorVertex) * 24
			},
			&(SDL_GPUBufferRegion) {
				.buffer = SceneIndexBuffer,
				.offset = 0,
				.size = sizeof(Uint16) * 36
			},
			false
		);

		SDL_EndGPUCopyPass(copyPass);
		SDL_SubmitGPUCommandBuffer(uploadCmdBuf);
		SDL_ReleaseGPUTransferBuffer(context->Device, bufferTransferBuffer);
	}

    Time = 0;
    return 0;
}

static int Update(Context* context)
{
    Time += context->DeltaTime;
    return 0;
}

static int Draw(Context* context)
{
    SDL_GPUCommandBuffer* cmdbuf = SDL_AcquireGPUCommandBuffer(context->Device);
	if (cmdbuf == NULL)
	{
		SDL_Log("AcquireGPUCommandBuffer failed: %s", SDL_GetError());
		return -1;
	}

	SDL_GPUTexture* swapchainTexture;
    Uint32 width, height;
	if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmdbuf, context->Window, &swapchainTexture, &width, &height)) {
		SDL_Log("WaitAndAcquireGPUSwapchainTexture failed: %s", SDL_GetError());
		return -1;
	}

    if (swapchainTexture != NULL)
	{
		// Render the 3D Scene (Color and Depth pass)
		float nearPlane = 20.0f;
		float farPlane = 60.0f;

		Matrix4x4 proj = Matrix4x4_CreatePerspectiveFieldOfView(
			75.0f * SDL_PI_F / 180.0f,
			width / (float)height,
			nearPlane,
			farPlane
		);
		Matrix4x4 view = Matrix4x4_CreateLookAt(
			(Vector3) { SDL_cosf(Time) * 30, 30, SDL_sinf(Time) * 30 },
			(Vector3) { 0, 0, 0 },
			(Vector3) { 0, 1, 0 }
		);

		Matrix4x4 viewproj = Matrix4x4_Multiply(view, proj);

		SDL_GPUColorTargetInfo colorTargetInfo = { 0 };
		colorTargetInfo.texture = swapchainTexture;
		colorTargetInfo.clear_color = (SDL_FColor){ 0.0f, 0.0f, 0.0f, 0.0f };
		colorTargetInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		colorTargetInfo.store_op = SDL_GPU_STOREOP_STORE;

		SDL_GPUDepthStencilTargetInfo2 depthStencilTargetInfo = { 0 };
		depthStencilTargetInfo.texture = SceneDepthTexture;
		depthStencilTargetInfo.cycle = true;
		depthStencilTargetInfo.clear_depth = 1;
		depthStencilTargetInfo.clear_stencil = 0;
		depthStencilTargetInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		depthStencilTargetInfo.store_op = SDL_GPU_STOREOP_STORE;
		depthStencilTargetInfo.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		depthStencilTargetInfo.stencil_store_op = SDL_GPU_STOREOP_STORE;

		SDL_GPUTimestampInfo timestampInfo = { 0 };
		timestampInfo.timestamp_buffer = QueryInfos[QueryIndex].timestampBuffer;
		timestampInfo.pass_start_timestamp_offset = 0;
		timestampInfo.pass_end_timestamp_offset = 8;

        SDL_GPURenderPassInfo renderPassInfo = { 0 };
        renderPassInfo.color_target_infos = &colorTargetInfo;
        renderPassInfo.num_color_targets = 1;
        renderPassInfo.depth_stencil_target_info = &depthStencilTargetInfo;
		renderPassInfo.timestamp_info = &timestampInfo;

		SDL_PushGPUVertexUniformData(cmdbuf, 0, &viewproj, sizeof(viewproj));
		SDL_PushGPUFragmentUniformData(cmdbuf, 0, (float[]) { nearPlane, farPlane }, 8);

		SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass2(cmdbuf, &renderPassInfo);
		SDL_BindGPUVertexBuffers(renderPass, 0, &(SDL_GPUBufferBinding){.buffer = SceneVertexBuffer, .offset = 0 }, 1);
		SDL_BindGPUIndexBuffer(renderPass, &(SDL_GPUBufferBinding){ .buffer = SceneIndexBuffer, .offset = 0 }, SDL_GPU_INDEXELEMENTSIZE_16BIT);
		SDL_BindGPUGraphicsPipeline(renderPass, ScenePipeline);
		SDL_DrawGPUIndexedPrimitives(renderPass, 36, 1, 0, 0, 0);
		SDL_EndGPURenderPass(renderPass);

		SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmdbuf);
		SDL_DownloadFromGPUBuffer(
			copyPass,
			&(SDL_GPUBufferRegion) {
				.buffer = QueryInfos[QueryIndex].timestampBuffer,
				.offset = 0,
				.size = 16
			},
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = QueryInfos[QueryIndex].transferBuffer,
				.offset = 0
			});
		SDL_EndGPUCopyPass(copyPass);
    }

	QueryInfos[QueryIndex].fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmdbuf);
	QueryIndex = (QueryIndex + 1) % QUERY_INFO_COUNT;

	while (QueryInfos[PendingQueryIndex].fence != NULL) {
		if (SDL_QueryGPUFence(context->Device, QueryInfos[PendingQueryIndex].fence)) {
			Uint64 *mapPointer = SDL_MapGPUTransferBuffer(
				context->Device,
				QueryInfos[PendingQueryIndex].transferBuffer,
				false
			);

			float duration = (mapPointer[1] - mapPointer[0]) * TimestampFrequency / 1000000;
			SDL_Log("timestamp start: %llu, timestamp end: %llu", mapPointer[0], mapPointer[1]);
			SDL_Log("Frame %i render pass duration: %fms", PendingQueryFrame, duration);
			SDL_UnmapGPUTransferBuffer(context->Device, QueryInfos[PendingQueryIndex].transferBuffer);

			SDL_ReleaseGPUFence(context->Device, QueryInfos[PendingQueryIndex].fence);
			QueryInfos[PendingQueryIndex].fence = NULL;

			PendingQueryIndex = (PendingQueryIndex + 1) % QUERY_INFO_COUNT;
			PendingQueryFrame += 1;
		}
	}

    return 0;
}

static void Quit(Context* context)
{
    SDL_ReleaseGPUGraphicsPipeline(context->Device, ScenePipeline);
	SDL_ReleaseGPUBuffer(context->Device, SceneVertexBuffer);
	SDL_ReleaseGPUBuffer(context->Device, SceneIndexBuffer);

    CommonQuit(context);
}

Example Query_Example = { "Query", Init, Update, Draw, Quit };
