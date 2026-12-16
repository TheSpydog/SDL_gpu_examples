#include "Common.h"

static SDL_GPUGraphicsPipeline* ScenePipeline;
static SDL_GPUBuffer* ScenePositionBuffer;
static SDL_GPUBuffer* SceneColorBuffer;
static SDL_GPUBuffer* SceneIDBuffer0;
static SDL_GPUBuffer* SceneIDBuffer1;
static SDL_GPUBuffer* SceneIndexBuffer;

static SDL_GPUBuffer* SceneTransformBuffer;
static SDL_GPUTransferBuffer *TransformTransferBuffer;
static SDL_GPUTexture* SceneDepthTexture;

static float Time;
static float SceneWidth, SceneHeight;

typedef struct QueryInfo
{
	SDL_GPUBuffer* timestampBuffer;
	SDL_GPUBuffer* occlusionBuffer;
	SDL_GPUFence *fence;
	SDL_GPUTransferBuffer *transferBuffer;
} QueryInfo;

// Assuming that we get limited by frames in flight.
#define QUERY_INFO_COUNT 3
static QueryInfo QueryInfos[QUERY_INFO_COUNT];
static int QueryIndex;
static int PendingQueryIndex;
static int PendingQueryFrame;

static float TimestampFrequency;

static int Init(Context* context)
{
    int result = CommonInit(context, 0);
    if (result < 0)
    {
        return result;
    }

	Time = 0;
	QueryIndex = 0;
	PendingQueryIndex = 0;
	PendingQueryFrame = 0;
	SDL_zeroa(QueryInfos);
	// FIXME: what if this returns 0?
	TimestampFrequency = SDL_GetGPUTimestampFrequency(context->Device);
	SDL_Log("Timestamp frequency: %f", TimestampFrequency);

    {
        SDL_GPUShader* sceneVertexShader = LoadShader(context->Device, "PositionColorMultiTransform.vert", 0, 1, 1, 0);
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
				.num_vertex_buffers = 3,
				.vertex_buffer_descriptions = (SDL_GPUVertexBufferDescription[]){{
					.slot = 0,
					.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
					.pitch = sizeof(PositionVertex)
				}, {
					.slot = 1,
					.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
					.pitch = sizeof(Color)
				}, {
					.slot = 2,
					.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
					.pitch = sizeof(Uint32)
				}},
				.num_vertex_attributes = 3,
				.vertex_attributes = (SDL_GPUVertexAttribute[]){{
					.buffer_slot = 0,
					.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,
					.location = 0,
				}, {
					.buffer_slot = 1,
					.format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
					.location = 1,
				}, {
					.buffer_slot = 2,
					.format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
					.location = 2,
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
		ScenePositionBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_VERTEX,
				.size = sizeof(PositionVertex) * 24
			}
		);

		SceneColorBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_VERTEX,
				.size = sizeof(Color) * 24
			}
		);

		SceneIDBuffer0 = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_VERTEX,
				.size = sizeof(Uint32) * 24
			}
		);

		SceneIDBuffer1 = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_VERTEX,
				.size = sizeof(Uint32) * 24
			}
		);

		SceneIndexBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo) {
				.usage = SDL_GPU_BUFFERUSAGE_INDEX,
				.size = sizeof(Uint16) * 36
			}
		);

		SceneTransformBuffer = SDL_CreateGPUBuffer(
			context->Device,
			&(SDL_GPUBufferCreateInfo){
				.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
				.size = sizeof(Matrix4x4) * 2
			}
		);

		TransformTransferBuffer = SDL_CreateGPUTransferBuffer(
			context->Device,
			&(SDL_GPUTransferBufferCreateInfo){
				.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
				.size = sizeof(Matrix4x4) * 2
			}
		);

		for (Uint32 i = 0; i < QUERY_INFO_COUNT; i += 1) {
			QueryInfos[i].timestampBuffer = SDL_CreateGPUBuffer(
				context->Device,
				&(SDL_GPUBufferCreateInfo) {
					.usage = SDL_GPU_BUFFERUSAGE_QUERY,
					.size = 32
				});

			QueryInfos[i].occlusionBuffer = SDL_CreateGPUBuffer(
				context->Device,
				&(SDL_GPUBufferCreateInfo) {
					.usage = SDL_GPU_BUFFERUSAGE_QUERY,
					.size = 16
				}
			);

			QueryInfos[i].transferBuffer = SDL_CreateGPUTransferBuffer(
				context->Device,
				&(SDL_GPUTransferBufferCreateInfo){
					.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
					.size = 48
				}
			);
		}

		SDL_GPUTransferBuffer* bufferTransferBuffer = SDL_CreateGPUTransferBuffer(
			context->Device,
			&(SDL_GPUTransferBufferCreateInfo) {
				.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
				.size = ((sizeof(PositionVertex) + sizeof(Color) + sizeof(Uint32) * 2) * 24) + (sizeof(Uint16) * 36)
			}
		);

		void* transferData = SDL_MapGPUTransferBuffer(
			context->Device,
			bufferTransferBuffer,
			false
		);

		PositionVertex *positionData = transferData;

		positionData[0] = (PositionVertex) { -10, -10, -10 };
		positionData[1] = (PositionVertex) { 10, -10, -10 };
		positionData[2] = (PositionVertex) { 10, 10, -10 };
		positionData[3] = (PositionVertex) { -10, 10, -10 };

		positionData[4] = (PositionVertex) { -10, -10, 10 };
		positionData[5] = (PositionVertex) { 10, -10, 10 };
		positionData[6] = (PositionVertex) { 10, 10, 10 };
		positionData[7] = (PositionVertex) { -10, 10, 10 };

		positionData[8] = (PositionVertex) { -10, -10, -10 };
		positionData[9] = (PositionVertex) { -10, 10, -10 };
		positionData[10] = (PositionVertex) { -10, 10, 10 };
		positionData[11] = (PositionVertex) { -10, -10, 10 };

		positionData[12] = (PositionVertex) { 10, -10, -10, };
		positionData[13] = (PositionVertex) { 10, 10, -10, };
		positionData[14] = (PositionVertex) { 10, 10, 10, };
		positionData[15] = (PositionVertex) { 10, -10, 10 };

		positionData[16] = (PositionVertex) { -10, -10, -10 };
		positionData[17] = (PositionVertex) { -10, -10, 10 };
		positionData[18] = (PositionVertex) { 10, -10, 10 };
		positionData[19] = (PositionVertex) { 10, -10, -10 };

		positionData[20] = (PositionVertex) { -10, 10, -10 };
		positionData[21] = (PositionVertex) { -10, 10, 10 };
		positionData[22] = (PositionVertex) { 10, 10, 10 };
		positionData[23] = (PositionVertex) { 10, 10, -10 };

		Color *colorData = transferData + (sizeof(PositionVertex) * 24);

		colorData[0] = (Color) { 255, 0, 0, 255 };
		colorData[1] = (Color) { 255, 0, 0, 255 };
		colorData[2] = (Color) { 255, 0, 0, 255 };
		colorData[3] = (Color) { 255, 0, 0, 255 };

		colorData[4] = (Color) { 255, 255, 0, 255 };
		colorData[5] = (Color) { 255, 255, 0, 255 };
		colorData[6] = (Color) { 255, 255, 0, 255 };
		colorData[7] = (Color) { 255, 255, 0, 255 };

		colorData[8] = (Color)  { 255, 0, 255, 255 };
		colorData[9] = (Color)  { 255, 0, 255, 255 };
		colorData[10] = (Color) { 255, 0, 255, 255 };
		colorData[11] = (Color) { 255, 0, 255, 255 };

		colorData[12] = (Color) { 0, 255, 0, 255 };
		colorData[13] = (Color) { 0, 255, 0, 255 };
		colorData[14] = (Color) { 0, 255, 0, 255 };
		colorData[15] = (Color) { 0, 255, 0, 255 };

		colorData[16] = (Color) { 0, 255, 255, 255 };
		colorData[17] = (Color) { 0, 255, 255, 255 };
		colorData[18] = (Color) { 0, 255, 255, 255 };
		colorData[19] = (Color) { 0, 255, 255, 255 };

		colorData[20] = (Color) { 0, 0, 255, 255 };
		colorData[21] = (Color) { 0, 0, 255, 255 };
		colorData[22] = (Color) { 0, 0, 255, 255 };
		colorData[23] = (Color) { 0, 0, 255, 255 };

		Uint32 *idData = transferData + (sizeof(PositionVertex) + sizeof(Color)) * 24;

		for (Uint32 i = 0; i < 24; i += 1) {
			idData[i] = 0;
		}

		for (Uint32 i = 24; i < 48; i += 1) {
			idData[i] = 1;
		}

		Uint16 *indexData = transferData + (sizeof(PositionVertex) + sizeof(Color) + sizeof(Uint32) * 2) * 24;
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
				.buffer = ScenePositionBuffer,
				.offset = 0,
				.size = sizeof(PositionVertex) * 24
			},
			false
		);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = sizeof(PositionVertex) * 24
			},
			&(SDL_GPUBufferRegion) {
				.buffer = SceneColorBuffer,
				.offset = 0,
				.size = sizeof(Color) * 24
			},
			false
		);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = (sizeof(PositionVertex) + sizeof(Color)) * 24
			},
			&(SDL_GPUBufferRegion) {
				.buffer = SceneIDBuffer0,
				.offset = 0,
				.size = sizeof(Uint32) * 24
			},
			false
		);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = (sizeof(PositionVertex) + sizeof(Color) + sizeof(Uint32)) * 24
			},
			&(SDL_GPUBufferRegion) {
				.buffer = SceneIDBuffer1,
				.offset = 0,
				.size = sizeof(Uint32) * 24
			},
			false
		);

		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = bufferTransferBuffer,
				.offset = (sizeof(PositionVertex) + sizeof(Color) + sizeof(Uint32) * 2) * 24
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
		float nearPlane = 20.0f;
		float farPlane = 300.0f;

		Matrix4x4 proj = Matrix4x4_CreatePerspectiveFieldOfView(
			75.0f * SDL_PI_F / 180.0f,
			width / (float)height,
			nearPlane,
			farPlane
		);
		Matrix4x4 view = Matrix4x4_CreateLookAt(
			(Vector3) { 0, 10, 30 },
			(Vector3) { 0, 0, 0 },
			(Vector3) { 0, 1, 0 }
		);

		Matrix4x4 *transforms = SDL_MapGPUTransferBuffer(
			context->Device,
			TransformTransferBuffer,
			true);

		transforms[0] = Matrix4x4_CreateRotationZ(2 * SDL_cosf(Time));
		transforms[1] = Matrix4x4_CreateTranslation(60 * SDL_sinf(Time), 0, -80);

		SDL_GPUTimestampInfo timestampInfo = { 0 };
		timestampInfo.timestamp_buffer = QueryInfos[QueryIndex].timestampBuffer;
		timestampInfo.pass_start_timestamp_offset = 0;
		timestampInfo.pass_end_timestamp_offset = 8;

		SDL_GPUCopyPassInfo copyPassInfo = { 0 };
		copyPassInfo.timestamp_info = &timestampInfo;

		SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass2(cmdbuf, &copyPassInfo);
		SDL_UploadToGPUBuffer(
			copyPass,
			&(SDL_GPUTransferBufferLocation){
				.transfer_buffer = TransformTransferBuffer,
			},
			&(SDL_GPUBufferRegion){
				.buffer = SceneTransformBuffer,
				.size = sizeof(Matrix4x4) * 2
			},
			false
		);
		SDL_EndGPUCopyPass(copyPass);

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

		timestampInfo.timestamp_buffer = QueryInfos[QueryIndex].timestampBuffer;
		timestampInfo.pass_start_timestamp_offset = 16;
		timestampInfo.pass_end_timestamp_offset = 24;

        SDL_GPURenderPassInfo renderPassInfo = { 0 };
        renderPassInfo.color_target_infos = &colorTargetInfo;
        renderPassInfo.num_color_targets = 1;
        renderPassInfo.depth_stencil_target_info = &depthStencilTargetInfo;
		renderPassInfo.timestamp_info = &timestampInfo;
		renderPassInfo.occlusion_buffer = QueryInfos[QueryIndex].occlusionBuffer;

		SDL_PushGPUVertexUniformData(cmdbuf, 0, &viewproj, sizeof(viewproj));
		SDL_PushGPUFragmentUniformData(cmdbuf, 0, (float[]) { nearPlane, farPlane }, 8);

		SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass2(cmdbuf, &renderPassInfo);
		SDL_BindGPUVertexBuffers(renderPass, 0, (SDL_GPUBufferBinding[]){{
			.buffer = ScenePositionBuffer,
		}, {
			.buffer = SceneColorBuffer
		}, {
			.buffer = SceneIDBuffer0
		}}, 3);
		SDL_BindGPUIndexBuffer(renderPass, &(SDL_GPUBufferBinding){ .buffer = SceneIndexBuffer, .offset = 0 }, SDL_GPU_INDEXELEMENTSIZE_16BIT);
		SDL_BindGPUVertexStorageBuffers(renderPass, 0, &SceneTransformBuffer, 1);
		SDL_BindGPUGraphicsPipeline(renderPass, ScenePipeline);
		SDL_DrawGPUIndexedPrimitives(renderPass, 36, 1, 0, 0, 0);

		SDL_BindGPUVertexBuffers(renderPass, 2, &(SDL_GPUBufferBinding){ .buffer = SceneIDBuffer1 }, 1);
		SDL_BeginGPUOcclusionQuery(renderPass, SDL_GPU_OCCLUSION_QUERY_PRECISE, 8);
		SDL_DrawGPUIndexedPrimitives(renderPass, 36, 1, 0, 0, 0);
		SDL_EndGPUOcclusionQuery(renderPass, 8);

		SDL_EndGPURenderPass(renderPass);

		copyPass = SDL_BeginGPUCopyPass(cmdbuf);
		SDL_DownloadFromGPUBuffer(
			copyPass,
			&(SDL_GPUBufferRegion) {
				.buffer = QueryInfos[QueryIndex].timestampBuffer,
				.offset = 0,
				.size = 32
			},
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = QueryInfos[QueryIndex].transferBuffer,
				.offset = 0
			});
		SDL_DownloadFromGPUBuffer(
			copyPass,
			&(SDL_GPUBufferRegion) {
				.buffer = QueryInfos[QueryIndex].occlusionBuffer,
				.offset = 8,
				.size = 8
			},
			&(SDL_GPUTransferBufferLocation) {
				.transfer_buffer = QueryInfos[QueryIndex].transferBuffer,
				.offset = 32
			});
		SDL_EndGPUCopyPass(copyPass);
    }

	QueryInfos[QueryIndex].fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmdbuf);
	QueryIndex = (QueryIndex + 1) % QUERY_INFO_COUNT;

	while (QueryInfos[PendingQueryIndex].fence != NULL) {
		if (SDL_QueryGPUFence(context->Device, QueryInfos[PendingQueryIndex].fence)) {
			Uint64 *queryPointer = SDL_MapGPUTransferBuffer(
				context->Device,
				QueryInfos[PendingQueryIndex].transferBuffer,
				false
			);

			float duration = (queryPointer[1] - queryPointer[0]) * TimestampFrequency / 1000000;
			SDL_Log("Frame %i copy pass duration: %fms", PendingQueryFrame, duration);
			duration = (queryPointer[3] - queryPointer[2]) * TimestampFrequency / 1000000;
			SDL_Log("Frame %i render pass duration: %fms", PendingQueryFrame, duration);
			SDL_Log("occlusion: %llu", queryPointer[4]);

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
	SDL_ReleaseGPUBuffer(context->Device, ScenePositionBuffer);
	SDL_ReleaseGPUBuffer(context->Device, SceneColorBuffer);
	SDL_ReleaseGPUBuffer(context->Device, SceneIDBuffer0);
	SDL_ReleaseGPUBuffer(context->Device, SceneIDBuffer1);
	SDL_ReleaseGPUBuffer(context->Device, SceneIndexBuffer);
	SDL_ReleaseGPUTexture(context->Device, SceneDepthTexture);
	SDL_ReleaseGPUBuffer(context->Device, SceneTransformBuffer);
	SDL_ReleaseGPUTransferBuffer(context->Device, TransformTransferBuffer);

	for (Uint32 i = 0; i < QUERY_INFO_COUNT; i += 1) {
		SDL_ReleaseGPUBuffer(context->Device, QueryInfos[i].occlusionBuffer);
		SDL_ReleaseGPUBuffer(context->Device, QueryInfos[i].timestampBuffer);
		SDL_ReleaseGPUTransferBuffer(context->Device, QueryInfos[i].transferBuffer);
	}

    CommonQuit(context);
}

Example Query_Example = { "Query", Init, Update, Draw, Quit };
