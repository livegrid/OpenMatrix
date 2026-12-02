<script>
  // @ts-nocheck
  import Toggle from "@/components/Toggle.svelte";
  import { state, updateCO2Indicator } from "@/store";

  let saving = false;
  let error = "";

  $: enabled = $state?.settings?.co2Indicator?.enabled ?? false;
  $: ppm = $state?.environment?.co2?.value ?? 0;

  // Same colour stops as the firmware, for the preview swatch.
  const STOPS = [
    [600, [0, 200, 80]],
    [800, [90, 220, 0]],
    [1000, [255, 200, 0]],
    [1400, [255, 110, 0]],
    [2000, [255, 0, 0]],
  ];
  const colorFor = (v) => {
    if (!v || v <= STOPS[0][0]) return `rgb(${STOPS[0][1].join(",")})`;
    for (let i = 1; i < STOPS.length; i++) {
      if (v <= STOPS[i][0]) {
        const [p0, c0] = STOPS[i - 1];
        const [p1, c1] = STOPS[i];
        const t = (v - p0) / (p1 - p0);
        return `rgb(${c0.map((c, k) => Math.round(c + (c1[k] - c) * t)).join(",")})`;
      }
    }
    return `rgb(${STOPS[STOPS.length - 1][1].join(",")})`;
  };

  const toggle = async (e) => {
    saving = true;
    error = "";
    try {
      const res = await updateCO2Indicator({ enabled: e.detail });
      if (res.status !== 200) error = "Failed to save.";
    } catch (err) {
      console.error(err);
      error = "Device did not respond.";
    } finally {
      saving = false;
    }
  };
</script>

<div class="w-full relative flex flex-col gap-y-6 overflow-hidden rounded-md border border-zinc-200 dark:border-zinc-900 bg-white/50 dark:bg-black/30 px-4 py-5 sm:px-6 sm:py-6">
  <div class="flex flex-col gap-y-2">
    <div class="flex flex-row justify-between items-center mb-2">
      <div class="truncate text-lg font-medium text-zinc-800 dark:text-zinc-300">CO2 Indicator</div>
      {#if saving}<span class="text-xs text-zinc-500">Saving…</span>{/if}
    </div>
    <hr class="border-zinc-200 dark:border-zinc-900" />
  </div>

  {#if error}<div class="text-sm text-red-600">{error}</div>{/if}

  <div class="flex flex-row gap-x-3 justify-between items-center" title="A small square in the top-right corner of the display that changes colour with the CO2 level.">
    <div class="flex items-center gap-x-3">
      <span class="inline-block h-4 w-4 rounded-[3px] ring-2 ring-black" style={`background:${ppm > 0 ? colorFor(ppm) : "rgb(70,70,70)"}`}></span>
      <div class="flex flex-col">
        <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Show CO2 light</div>
        <div class="text-xs text-zinc-500 dark:text-zinc-400">
          {ppm > 0 ? `${Math.round(ppm)} ppm now` : "Waiting for a reading"} · green ≤600, yellow 1000, red ≥2000
        </div>
      </div>
    </div>
    <Toggle checked={enabled} on:change={toggle} />
  </div>
</div>
