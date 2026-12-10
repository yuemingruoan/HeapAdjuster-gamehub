export async function prepare(ctx) {
  const options = ctx?.self?.options || {};
  const raw = options.heap_size_mb ?? "750";
  const parsed = Number.parseInt(String(raw), 10);
  const heapSizeMb = Number.isFinite(parsed) && parsed >= 256 && parsed <= 2047 ? parsed : 750;

  await sdk.loader.call("gamehub.config", {
    section: "heap_adjuster",
    entries: {
      heap_size_mb: heapSizeMb,
    },
  });

  await sdk.loader.call("gamehub.plugin", {
    entry: "HeapAdjuster.ghmod.dll",
    kind: "native",
    enabled_by_default: true,
  });

  sdk.log.info(`HeapAdjuster configured for ${heapSizeMb} MiB`);
}
