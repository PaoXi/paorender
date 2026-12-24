onmessage = async ({ data: { module, memory, tid, sp, seqPtr } }) => {
  const { exports: x } = await WebAssembly.instantiate(module, { env: { memory, now: () => performance.now() } });
  x.__stack_pointer.value = sp;
  const seq = new Int32Array(memory.buffer, seqPtr, 1);
  let last = 0; postMessage('ready');
  for (;;) {
    Atomics.wait(seq, 0, last); last = Atomics.load(seq, 0);
    if (tid >= (last & 63)) continue;                    // low bits: how many workers this frame needs
    let done; try { done = x.run_frame(tid); } catch (e) { return postMessage({ error: String(e.stack) }); }
    if (done) postMessage('done');
  }
};
