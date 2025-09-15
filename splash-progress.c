#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm/drm_fourcc.h>
#include <math.h>

struct splash_context {
    int drm_fd;
    uint32_t crtc_id;
    uint32_t connector_id;
    drmModeModeInfo *mode;
    
    // Primary framebuffer
    uint32_t primary_fb;
    void *primary_map;
    size_t primary_size;
    
    // Overlay framebuffer
    uint32_t overlay_fb;
    void *overlay_map;
    uint32_t overlay_width;
    uint32_t overlay_height;
    size_t overlay_size;
};

void load_raw_background(struct splash_context *ctx, const char *filename) {
    int fd = open(filename, O_RDONLY);
    if (fd < 0) {
        perror("Failed to open raw image");
        return;
    }
    
    // Read the raw image data directly into the framebuffer
    ssize_t bytes_read = read(fd, ctx->primary_map, ctx->primary_size);
    if (bytes_read < 0) {
        perror("Failed to read raw image");
    } else if (bytes_read != ctx->primary_size) {
        fprintf(stderr, "Warning: Raw image size (%zd) doesn't match framebuffer (%zd)\n", 
                bytes_read, ctx->primary_size);
    }
    
    close(fd);
    printf("Loaded background image: %s\n", filename);
}

// Helper function to create a framebuffer
int create_framebuffer(int drm_fd, int width, int height, 
                      uint32_t *fb_id, void **map, size_t *size) {
    struct drm_mode_create_dumb create_req = {0};
    create_req.width = width;
    create_req.height = height;
    create_req.bpp = 32;
    
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &create_req) < 0) {
        perror("DRM_IOCTL_MODE_CREATE_DUMB failed");
        return -1;
    }
    
    uint32_t handles[4] = {create_req.handle};
    uint32_t strides[4] = {create_req.pitch};
    uint32_t offsets[4] = {0};
    
    if (drmModeAddFB2(drm_fd, width, height, DRM_FORMAT_ARGB8888, 
                     handles, strides, offsets, fb_id, 0)) {
        perror("drmModeAddFB2 failed");
        return -1;
    }
    
    struct drm_mode_map_dumb map_req = {0};
    map_req.handle = create_req.handle;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &map_req)) {
        perror("DRM_IOCTL_MODE_MAP_DUMB failed");
        return -1;
    }
    
    *map = mmap(0, create_req.size, PROT_READ | PROT_WRITE, 
               MAP_SHARED, drm_fd, map_req.offset);
    *size = create_req.size;
    
    return 0;
}

void setup_primary_framebuffer(struct splash_context *ctx, const char *image_path) {
    // Create the framebuffer
    if (create_framebuffer(ctx->drm_fd, ctx->mode->hdisplay, ctx->mode->vdisplay,
                          &ctx->primary_fb, &ctx->primary_map, &ctx->primary_size) == 0) {
        
        if (image_path && access(image_path, R_OK) == 0) {
            // Load your custom raw image
            load_raw_background(ctx, image_path);
        } else {
            // Fallback: Fill with a nice gradient background
            //create_fallback_background(ctx);
        }
        
        // Set CRTC to use this framebuffer
        drmModeSetCrtc(ctx->drm_fd, ctx->crtc_id, ctx->primary_fb, 
                      0, 0, &ctx->connector_id, 1, ctx->mode);
    }
}


void cleanup_splash(struct splash_context *ctx) {
    if (ctx->primary_map) {
        munmap(ctx->primary_map, ctx->primary_size);
        drmModeRmFB(ctx->drm_fd, ctx->primary_fb);
    }
    if (ctx->overlay_map) {
        munmap(ctx->overlay_map, ctx->overlay_size);
        drmModeRmFB(ctx->drm_fd, ctx->overlay_fb);
    }
    if (ctx->drm_fd >= 0) {
        close(ctx->drm_fd);
    }
}

int init_splash(struct splash_context *ctx,  const char *image_path) {
    ctx->drm_fd = -1;
    
    // Open DRM device
    ctx->drm_fd = open("/dev/dri/card0", O_RDWR);
    if (ctx->drm_fd < 0) {
        perror("Failed to open DRM device");
        return -1;
    }
    
    // Find first connected connector
    drmModeRes *resources = drmModeGetResources(ctx->drm_fd);
    if (!resources) {
        perror("drmModeGetResources failed");
        return -1;
    }
    
    for (int i = 0; i < resources->count_connectors; i++) {
        drmModeConnector *conn = drmModeGetConnector(ctx->drm_fd, resources->connectors[i]);
        if (conn && conn->connection == DRM_MODE_CONNECTED) {
            ctx->connector_id = conn->connector_id;
            ctx->mode = &conn->modes[0]; // Use first mode
            ctx->crtc_id = resources->crtcs[0]; // Use first CRTC
            break;
        }
        if (conn) drmModeFreeConnector(conn);
    }
    
    drmModeFreeResources(resources);
    
    if (!ctx->mode) {
        fprintf(stderr, "No connected display found\n");
        return -1;
    }
    
    printf("Display: %dx%d@%dHz\n", ctx->mode->hdisplay, ctx->mode->vdisplay, ctx->mode->vrefresh);
    
       // Set up primary framebuffer with your image
    setup_primary_framebuffer(ctx, image_path);

    return 0;
}


static void draw_circular_moving_dot(struct splash_context *ctx, int frame) {
    if (!ctx->primary_map) return;
    
    uint32_t *primary = ctx->primary_map;
    const int screen_width = ctx->mode->hdisplay;
    const int screen_height = ctx->mode->vdisplay;
    
    const int center_x = screen_width / 2;
    const int center_y = screen_height * 0.92;
    const int num_dots = 7;
    const int dot_spacing = 20;
    const int dot_radius = 8;
    
    const int active_dot = frame % num_dots;
    
    // Calculate position of first dot
    const int first_dot_x = center_x - ((num_dots - 1) * dot_spacing) / 2;
    
    for (int i = 0; i < num_dots; i++) {
        const int dot_x = first_dot_x + (i * dot_spacing);
        const int dot_y = center_y;
        const uint32_t dot_color = (i == active_dot) ? 0xFF93C2F8 : 0xFF002D56;
        
        // Draw circle (optimized without sqrt)
        for (int dy = -dot_radius; dy <= dot_radius; dy++) {
            for (int dx = -dot_radius; dx <= dot_radius; dx++) {
                if (dx*dx + dy*dy <= dot_radius*dot_radius) {
                    const int px = dot_x + dx;
                    const int py = dot_y + dy;
                    if (px >= 0 && px < screen_width && py >= 0 && py < screen_height) {
                        primary[py * screen_width + px] = dot_color;
                    }
                }
            }
        }
    }
}

int main(int argc, char *argv[]) {
    struct splash_context ctx = {0};
    
    const char *image_path = NULL;
    if (argc > 1) {
        image_path = argv[1];
    }
    
    if (init_splash(&ctx, image_path) == 0) {  // Note: &ctx here
        printf("Splash with background image started!\n");
        
        int frame = 0;
        while (1) {
  	    draw_circular_moving_dot(&ctx, frame);

            // Refresh the display
            drmModeSetCrtc(ctx.drm_fd, ctx.crtc_id, ctx.primary_fb,  // Note: ctx. (not ctx->)
                          0, 0, &ctx.connector_id, 1, ctx.mode);
            
            frame++;
            usleep(500000); // 20 FPS
            
            // Break after some time for testing
            if (frame > 1000) break;
        }
        
        printf("Splash stopped\n");
    }
    
    cleanup_splash(&ctx);  // Note: &ctx here
    return 0;
}
