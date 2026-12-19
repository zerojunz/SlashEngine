Module["preRun"] = [].concat(Module["preRun"] || [], () => {
  const state = (Module["slashWebGpu"] = { device: null, unavailable: "", errors: [] });
  const gpu = typeof navigator != "undefined" ? navigator["gpu"] : undefined;
  if (!gpu) {
    state.unavailable = "this browser has no WebGPU";
    return;
  }
  addRunDependency("slash-webgpu");
  gpu
    .requestAdapter()
    .then((adapter) => {
      if (!adapter) {
        state.unavailable = "the browser offered no WebGPU adapter";
        return null;
      }
      const features = ["texture-compression-bc", "texture-compression-astc"].filter((name) =>
        adapter.features.has(name)
      );
      const limits = {
        maxStorageBufferBindingSize: adapter.limits.maxStorageBufferBindingSize,
        maxBufferSize: adapter.limits.maxBufferSize,
      };
      return adapter.requestDevice({ requiredFeatures: features, requiredLimits: limits });
    })
    .then((device) => {
      if (!device) {
        return;
      }
      device.addEventListener("uncapturederror", (event) => {
        state.errors.push(event.error.message);
      });
      device.lost.then((info) => {
        if (info.reason != "destroyed") {
          state.errors.push("the WebGPU device was lost: " + info.message);
        }
      });
      state.device = device;
    })
    .catch((error) => {
      state.unavailable = "asking for a WebGPU device failed: " + error;
    })
    .finally(() => removeRunDependency("slash-webgpu"));
});
