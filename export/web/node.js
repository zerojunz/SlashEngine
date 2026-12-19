if (ENVIRONMENT_IS_NODE && typeof window == "undefined") {
  Module["preRun"] = [].concat(Module["preRun"] || [], () => {
    globalThis.window = { location: { search: "" } };
  });
}
