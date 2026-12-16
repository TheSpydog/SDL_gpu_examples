// This example exists to verify that graphics stage resource writes work.

#include "Common.h"

static SDL_GPUGraphicsPipeline* ScenePipeline;
static SDL_GPUBuffer* SceneVertexBuffer;
static SDL_GPUBuffer* SceneIndexBuffer;
static SDL_GPUTexture* SceneColorTexture;
static SDL_GPUTexture* SceneDepthTexture;
static SDL_GPUTexture* StorageWriteTexture;
static SDL_GPUBuffer* SceneVertexProcessBuffer;
static SDL_GPUBuffer* ScenePixelWriteBuffer;
static SDL_GPUTexture* SceneBufferCopyTexture;
static SDL_GPUTransferBuffer *SceneTransferBuffer;

static SDL_GPUSampler* NearestSampler;

static float Time;
static int SceneWidth, SceneHeight;

typedef struct DownloadInfo
{
	SDL_GPUFence *fence;
	SDL_GPUTransferBuffer *transferBuffer;
} DownloadInfo;

// Assuming that we get limited by frames in flight.
#define DOWNLOAD_INFO_COUNT 3
static DownloadInfo DownloadInfos[DOWNLOAD_INFO_COUNT];
static int DownloadIndex;
static int PendingDownloadIndex;
static int PendingDownloadFrame;

static int Init(Context* context)
{
	int result = CommonInit(context, 0);
	if (result < 0)
	{
		return result;
	}

    DownloadIndex = 0;
	PendingDownloadIndex = 0;
	PendingDownloadFrame = 0;
	SDL_zeroa(DownloadInfos);

	// Creates the Shaders & Pipelines
	{
		SDL_GPUShader* sceneVertexShader = LoadShader2(context->Device, "PositionColorTransformWrite.vert", 0, 1, 0, 0, 1, 0);
		if (sceneVertexShader == NULL)
		{
			SDL_Log("Failed to create 'PositionColorTransform' vertex shader!");
			return -1;
		}

		SDL_GPUShader* sceneFragmentShader = LoadShader2(context->Device, "GraphicsResourceWrite.frag", 0, 0, 0, 0, 1, 1);
		if (sceneFragmentShader == NULL)
		{
			SDL_Log("Failed to create fragment shader!");
			return -1;
		}

		SDL_GPUShader* fullscreenVertexShader = LoadShader(context->Device, "Fullscreen.vert", 0, 0, 0, 0);
		if (fullscreenVertexShader == NULL)
		{
			SDL_Log("Failed to create fullscreen vertex shader!");
			return -1;
		}

		SDL_GPUShader* depthFragmentShader = LoadShader(context->Device, "DepthSample.frag", 1, 0, 0, 0);
		if (depthFragmentShader == NULL)
		{
			SDL_Log("Failed to create depth sample shader!");
			return -1;
		}

		SDL_GPUGraphicsPipelineCreateInfo pipelineCreateInfo = {
			.target_info = {
				.color_target_descriptions = &(SDL_GPUColorTargetDescription){
                    .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
					.blend_state = {
						.enable_blend = true,
						.color_blend_op = SDL_GPU_BLENDOP_ADD,
						.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
						.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
						.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
						.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
						.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
					}
                },
                .num_color_targets = 1,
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
		SDL_ReleaseGPUShader(context->Device, fullscreenVertexShader);
		SDL_ReleaseGPUShader(context->Device, depthFragmentShader);
	}

	// Create the Scene Textures
	{
		int w, h;
		SDL_GetWindowSizeInPixels(context->Window, &w, &h);
		SceneWidth = w / 2;
		SceneHeight = h / 2;

        SceneColorTexture = SDL_CreateGPUTexture(
            context->Device,
			&(SDL_GPUTextureCreateInfo) {
				.type = SDL_GPU_TEXTURETYPE_2D,
				.width = SceneWidth,
				.height = SceneHeight,
				.layer_count_or_depth = 1,
				.num_levels = 1,
				.sample_count = SDL_GPU_SAMPLECOUNT_1,
				.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
				.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER
			}
        );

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
				.usage =  SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET
			}
		);

        StorageWriteTexture = SDL_CreateGPUTexture(
            context->Device,
			&(SDL_GPUTextureCreateInfo) {
				.type = SDL_GPU_TEXTURETYPE_2D,
				.width = SceneWidth,
				.height = SceneHeight,
				.layer_count_or_depth = 1,
				.num_levels = 1,
				.sample_count = SDL_GPU_SAMPLECOUNT_1,
				.format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
				.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER
			}
        );

        SceneVertexProcessBuffer = SDL_CreateGPUBuffer(
            context->Device,
            &(SDL_GPUBufferCreateInfo){
                .usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_WRITE,
                .size = 4
            }
        );

        ScenePixelWriteBuffer = SDL_CreateGPUBuffer(
            context->Device,
            &(SDL_GPUBufferCreateInfo){
                .usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_WRITE,
                .size = 4
            }
        );

        SceneTransferBuffer = SDL_CreateGPUTransferBuffer(
            context->Device,
            &(SDL_GPUTransferBufferCreateInfo){
                .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                .size = 4
            }
        );

        Uint32 *ptr = SDL_MapGPUTransferBuffer(context->Device, SceneTransferBuffer, false);
        ptr[0] = 0;
        SDL_UnmapGPUTransferBuffer(context->Device, SceneTransferBuffer);
	}

	// Create Buffers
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

		SDL_GPUTransferBuffer* bufferTransferBuffer = SDL_CreateGPUTransferBuffer(
			context->Device,
			&(SDL_GPUTransferBufferCreateInfo) {
				.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
				.size = (sizeof(PositionColorVertex) * 24) + (sizeof(Uint16) * 36)
			}
		);

		for (Uint32 i = 0; i < DOWNLOAD_INFO_COUNT; i += 1) {
			DownloadInfos[i].transferBuffer = SDL_CreateGPUTransferBuffer(
				context->Device,
				&(SDL_GPUTransferBufferCreateInfo){
					.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
					.size = 8
				}
			);
		}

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

	// Create Sampler
	NearestSampler = SDL_CreateGPUSampler(context->Device, &(SDL_GPUSamplerCreateInfo){
		.min_filter = SDL_GPU_FILTER_NEAREST,
		.mag_filter = SDL_GPU_FILTER_NEAREST,
		.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
		.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
		.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
		.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT,
	});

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
	if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmdbuf, context->Window, &swapchainTexture, NULL, NULL)) {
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
			SceneWidth / (float)SceneHeight,
			nearPlane,
			farPlane
		);
		Matrix4x4 view = Matrix4x4_CreateLookAt(
			(Vector3) { SDL_cosf(Time) * 30, 30, SDL_sinf(Time) * 30 },
			(Vector3) { 0, 0, 0 },
			(Vector3) { 0, 1, 0 }
		);
		Matrix4x4 view2 = Matrix4x4_CreateLookAt(
			(Vector3) { SDL_cosf(Time) * 30, 30, SDL_cosf(Time) * 30 },
			(Vector3) { 0, 0, 0 },
			(Vector3) { 0, 1, 0 }
		);

		Matrix4x4 viewproj = Matrix4x4_Multiply(view, proj);

		SDL_GPUViewport viewport = {
			.x = 0,
			.y = 0,
			.w = SceneWidth,
			.h = SceneHeight,
			.min_depth = 0,
			.max_depth = 1
		};

        SDL_GPUCopyPass *clearBufferPass = SDL_BeginGPUCopyPass(cmdbuf);
        SDL_UploadToGPUBuffer(
            clearBufferPass,
            &(SDL_GPUTransferBufferLocation){
                .transfer_buffer = SceneTransferBuffer
            },
            &(SDL_GPUBufferRegion){
                .buffer = SceneVertexProcessBuffer,
                .size = 4
            },
            false
        );
        SDL_UploadToGPUBuffer(
            clearBufferPass,
            &(SDL_GPUTransferBufferLocation){
                .transfer_buffer = SceneTransferBuffer
            },
            &(SDL_GPUBufferRegion){
                .buffer = ScenePixelWriteBuffer,
                .size = 4
            },
            false);
        SDL_EndGPUCopyPass(clearBufferPass);

        SDL_GPURenderPass *clearPass = SDL_BeginGPURenderPass(
            cmdbuf,
            &(SDL_GPUColorTargetInfo){
                .texture = StorageWriteTexture,
                .load_op = SDL_GPU_LOADOP_CLEAR
            },
            1,
            NULL);
        SDL_EndGPURenderPass(clearPass);

        SDL_GPUColorTargetInfo colorTargetInfo = { 0 };
        colorTargetInfo.texture = SceneColorTexture;
		colorTargetInfo.clear_color = (SDL_FColor){ 0.0f, 0.0f, 0.0f, 1.0f };
		colorTargetInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		colorTargetInfo.store_op = SDL_GPU_STOREOP_STORE;

		SDL_GPUDepthStencilTargetInfo2 depthStencilTargetInfo = { 0 };
		depthStencilTargetInfo.texture = SceneDepthTexture;
		depthStencilTargetInfo.layer = 0;
		depthStencilTargetInfo.clear_depth = 1;
		depthStencilTargetInfo.clear_stencil = 0;
		depthStencilTargetInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		depthStencilTargetInfo.store_op = SDL_GPU_STOREOP_STORE;
		depthStencilTargetInfo.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		depthStencilTargetInfo.stencil_store_op = SDL_GPU_STOREOP_STORE;

        SDL_GPURenderPassInfo renderPassInfo = { 0 };
        renderPassInfo.color_target_infos = &colorTargetInfo;
        renderPassInfo.num_color_targets = 1;
        renderPassInfo.depth_stencil_target_info = &depthStencilTargetInfo;
        renderPassInfo.readwrite_vertex_storage_buffer_bindings = &(SDL_GPUStorageBufferReadWriteBinding){
            .buffer = SceneVertexProcessBuffer
        };
        renderPassInfo.num_readwrite_vertex_storage_buffer_bindings = 1;
        renderPassInfo.readwrite_fragment_storage_texture_bindings = &(SDL_GPUStorageTextureReadWriteBinding){
            .texture = StorageWriteTexture
        };
        renderPassInfo.num_readwrite_fragment_storage_texture_bindings = 1;
        renderPassInfo.readwrite_fragment_storage_buffer_bindings = &(SDL_GPUStorageBufferReadWriteBinding) {
            .buffer = ScenePixelWriteBuffer
        };
        renderPassInfo.num_readwrite_fragment_storage_buffer_bindings = 1;

        SDL_PushGPUVertexUniformData(cmdbuf, 0, &viewproj, sizeof(viewproj));
		SDL_PushGPUFragmentUniformData(cmdbuf, 0, (float[]) { nearPlane, farPlane }, 8);

		SDL_GPURenderPass* renderPass = SDL_BeginGPURenderPass2(cmdbuf, &renderPassInfo);
		SDL_SetGPUViewport(renderPass, &viewport);
		SDL_BindGPUVertexBuffers(renderPass, 0, &(SDL_GPUBufferBinding){.buffer = SceneVertexBuffer, .offset = 0 }, 1);
		SDL_BindGPUIndexBuffer(renderPass, &(SDL_GPUBufferBinding){ .buffer = SceneIndexBuffer, .offset = 0 }, SDL_GPU_INDEXELEMENTSIZE_16BIT);
		SDL_BindGPUGraphicsPipeline(renderPass, ScenePipeline);
		SDL_DrawGPUIndexedPrimitives(renderPass, 36, 1, 0, 0, 0);
		SDL_EndGPURenderPass(renderPass);

        SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(cmdbuf);
        SDL_DownloadFromGPUBuffer(
            copyPass,
            &(SDL_GPUBufferRegion){
                .buffer = SceneVertexProcessBuffer,
                .size = 4
            },
            &(SDL_GPUTransferBufferLocation){
                .transfer_buffer = DownloadInfos[DownloadIndex].transferBuffer,
                .offset = 0
            });
        SDL_DownloadFromGPUBuffer(
            copyPass,
            &(SDL_GPUBufferRegion){
                .buffer = ScenePixelWriteBuffer,
                .size = 4
            },
            &(SDL_GPUTransferBufferLocation){
                .transfer_buffer = DownloadInfos[DownloadIndex].transferBuffer,
                .offset = 4
            });
        SDL_EndGPUCopyPass(copyPass);

        // TODO
        // SDL_GPUCopyPassInfo copyPassInfo = { 0 };
        // SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass2(cmdbuf, &copyPassInfo);
        // SDL_CopyGPUBufferToTexture();
        // SDL_EndGPUCopyPass(copyPass);

        SDL_GPUBlitInfo blitInfo = { 0 };
        blitInfo.source.texture = SceneColorTexture;
        blitInfo.source.w = SceneWidth;
        blitInfo.source.h = SceneHeight;
        blitInfo.destination.texture = swapchainTexture;
        blitInfo.destination.w = SceneWidth;
        blitInfo.destination.h = SceneHeight;
        blitInfo.filter = SDL_GPU_FILTER_NEAREST;

        SDL_BlitGPUTexture(
            cmdbuf,
            &blitInfo);

        blitInfo.source.texture = StorageWriteTexture;
        blitInfo.destination.texture = swapchainTexture;
        blitInfo.destination.x = SceneWidth;
        blitInfo.destination.y = SceneHeight;
        blitInfo.load_op = SDL_GPU_LOADOP_LOAD;

        SDL_BlitGPUTexture(
            cmdbuf,
            &blitInfo);
	}

	DownloadInfos[DownloadIndex].fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmdbuf);
    DownloadIndex = (DownloadIndex + 1) % DOWNLOAD_INFO_COUNT;

	while (DownloadInfos[PendingDownloadIndex].fence != NULL) {
		if (SDL_QueryGPUFence(context->Device, DownloadInfos[PendingDownloadIndex].fence)) {
			Uint32 *dataPointer = SDL_MapGPUTransferBuffer(
				context->Device,
				DownloadInfos[PendingDownloadIndex].transferBuffer,
				false
			);
            SDL_Log("vertices processed on frame %u: %u", PendingDownloadFrame, dataPointer[0]);
			SDL_Log("pixels drawn on frame %u: %u", PendingDownloadFrame, dataPointer[1]);
			SDL_UnmapGPUTransferBuffer(context->Device, DownloadInfos[PendingDownloadIndex].transferBuffer);

			SDL_ReleaseGPUFence(context->Device, DownloadInfos[PendingDownloadIndex].fence);
			DownloadInfos[PendingDownloadIndex].fence = NULL;

			PendingDownloadIndex = (PendingDownloadIndex + 1) % DOWNLOAD_INFO_COUNT;
			PendingDownloadFrame += 1;
		}
	}

	return 0;
}

static void Quit(Context* context)
{
	SDL_ReleaseGPUGraphicsPipeline(context->Device, ScenePipeline);
	SDL_ReleaseGPUBuffer(context->Device, SceneVertexBuffer);
	SDL_ReleaseGPUBuffer(context->Device, SceneIndexBuffer);
    SDL_ReleaseGPUTexture(context->Device, SceneColorTexture);
    SDL_ReleaseGPUTexture(context->Device, SceneDepthTexture);
    SDL_ReleaseGPUTexture(context->Device, StorageWriteTexture);
    SDL_ReleaseGPUBuffer(context->Device, SceneVertexProcessBuffer);
    SDL_ReleaseGPUBuffer(context->Device, ScenePixelWriteBuffer);
    SDL_ReleaseGPUTexture(context->Device, SceneBufferCopyTexture);
    SDL_ReleaseGPUTransferBuffer(context->Device, SceneTransferBuffer);
	SDL_ReleaseGPUSampler(context->Device, NearestSampler);

    for (Uint32 i = 0; i < DOWNLOAD_INFO_COUNT; i += 1) {
        SDL_ReleaseGPUTransferBuffer(context->Device, DownloadInfos[i].transferBuffer);
    }

	CommonQuit(context);
}

Example GraphicsStageWrite_Example = { "GraphicsStageWrite", Init, Update, Draw, Quit };
