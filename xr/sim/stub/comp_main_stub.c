// Stub for Monado's comp_main when built with XRT_MODULE_COMPOSITOR_MAIN=OFF.
// Never called: target_instance.c only references it under
// #ifdef XRT_MODULE_COMPOSITOR_MAIN, and we always use the null compositor.
#include <stdint.h>
typedef int32_t xrt_result_t;
struct xrt_device;
struct comp_target_factory;
struct xrt_system_compositor;
xrt_result_t
comp_main_create_system_compositor(struct xrt_device *xdev,
                                   const struct comp_target_factory *ctf,
                                   struct xrt_system_compositor **out_xsysc)
{
    (void)xdev; (void)ctf; (void)out_xsysc;
    return -1; // XRT_ERROR_FAILED
}
