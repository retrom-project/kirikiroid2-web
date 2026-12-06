// WebGL client-side shadow cache for GL_DEPTH_WRITEMASK (0x0B72).
// Cocos2d-x RenderQueue::saveRenderState() queries glGetBooleanv(GL_DEPTH_WRITEMASK)
// twice per frame, which forces synchronous GPU-process IPC stalls in Chromium/ANGLE.
// Shadow-tracking glDepthMask per GLctx eliminates those stalls, skips redundant
// GLctx.depthMask calls, keeps both emscripten_gl* and gl* entrypoints synchronized,
// and resets cached state on webglcontextrestored.
addToLibrary({
  $krkr2TrackDepthMaskContext: (ctx) => {
    if (!ctx.__krkr2DepthMaskRestoredHook && ctx.canvas &&
        typeof ctx.canvas.addEventListener === 'function') {
      ctx.__krkr2DepthMaskRestoredHook = true;
      ctx.canvas.addEventListener('webglcontextrestored', () => {
        ctx.__krkr2DepthWriteMask = undefined;
      });
    }
  },
  emscripten_glDepthMask__deps: ['$krkr2TrackDepthMaskContext'],
  emscripten_glDepthMask: (flag) => {
    var enabled = !!flag;
    if (GLctx) {
      krkr2TrackDepthMaskContext(GLctx);
      if (GLctx.__krkr2DepthWriteMask === enabled) return;
      GLctx.__krkr2DepthWriteMask = enabled;
      GLctx.depthMask(enabled);
    }
  },
  glDepthMask: 'emscripten_glDepthMask',
  emscripten_glGetBooleanv__deps: ['$emscriptenWebGLGet', '$krkr2TrackDepthMaskContext'],
  emscripten_glGetBooleanv: (name_, p) => {
    if (name_ === 0x0B72 && p && GLctx) {
      krkr2TrackDepthMaskContext(GLctx);
      var val = GLctx.__krkr2DepthWriteMask;
      if (val === undefined) {
        val = !!GLctx.getParameter(0x0B72);
        GLctx.__krkr2DepthWriteMask = val;
      }
      {{{ makeSetValue('p', '0', 'val ? 1 : 0', 'i8') }}};
      return;
    }
    emscriptenWebGLGet(name_, p, {{{ cDefs.EM_FUNC_SIG_PARAM_B }}});
  },
  glGetBooleanv: 'emscripten_glGetBooleanv',
});
