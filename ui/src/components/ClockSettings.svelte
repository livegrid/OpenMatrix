<script>
  // @ts-nocheck
  import { onDestroy, onMount } from "svelte";
  import Toggle from "@/components/Toggle.svelte";
  import { state, updateClockSettings, fetchClockStatus, fetchTimezones } from "@/store";

  const EFFECTS = ["Morph", "Slide", "Shatter", "Random"];
  const LAYOUTS = ["Row (HH:MM)", "Stacked (hours over minutes)"];
  const POSITIONS = ["Top", "Middle", "Bottom"];
  const SIZES = ["Small", "Medium", "Large", "XL"];
  const COLORS = ["Aurora", "White", "Amber", "Ice", "Custom"];

  const inputClass =
    "min-w-[140px] bg-zinc-50 border border-zinc-200 text-zinc-900 text-sm rounded-lg focus:border-blue-500 block w-full px-2.5 py-1.5 dark:bg-zinc-900 dark:border-zinc-800 dark:text-white dark:focus:border-blue-500 disabled:opacity-50";

  let saving = false;
  let error = "";
  let status = null;
  let statusAt = 0;
  let now = Date.now();
  let timezones = [];
  let groups = [];
  const browserZone = Intl.DateTimeFormat().resolvedOptions().timeZone;

  $: clock = $state?.settings?.clock ?? {};
  // state.json keeps the colour as a number; the settings endpoint replies "#RRGGBB".
  $: customHex =
    typeof clock.customColor === "number"
      ? "#" + clock.customColor.toString(16).padStart(6, "0").toUpperCase()
      : (clock.customColor ?? "#40C8FF");

  // Group "Europe/Berlin" style names by region for the picker.
  $: groups = Object.entries(
    timezones.reduce((acc, name) => {
      const region = name.includes("/") ? name.split("/")[0] : "Other";
      (acc[region] ??= []).push(name);
      return acc;
    }, {})
  );

  const apply = async (changes) => {
    saving = true;
    error = "";
    try {
      const res = await updateClockSettings(changes);
      if (res.status !== 200) {
        const body = await res.json().catch(() => ({}));
        error = body?.message ?? "Failed to save clock settings.";
      }
      refreshStatus();
    } catch (err) {
      console.error(err);
      error = "Device did not respond.";
    } finally {
      saving = false;
    }
  };

  const refreshStatus = async () => {
    try {
      status = await fetchClockStatus();
      statusAt = Date.now();
    } catch (err) {
      console.warn(err);
    }
  };

  // Tick the device time locally between status polls.
  const pad = (n) => String(n).padStart(2, "0");
  $: deviceTime = (() => {
    if (!status?.local) return null;
    const [d, t] = status.local.split(" ");
    const [y, mo, da] = d.split("-").map(Number);
    const [h, mi, s] = t.split(":").map(Number);
    const base = Date.UTC(y, mo - 1, da, h, mi, s) + (now - statusAt);
    const dt = new Date(base);
    let hours = dt.getUTCHours();
    let suffix = "";
    if (clock.format24h === false) {
      suffix = hours >= 12 ? " PM" : " AM";
      hours = hours % 12 || 12;
    }
    return `${pad(hours)}:${pad(dt.getUTCMinutes())}:${pad(dt.getUTCSeconds())}${suffix}`;
  })();

  const detectLabel = {
    running: "Detecting…",
    ok: "Detected",
    failed: "Detection failed, retrying",
    idle: "",
  };

  let poll, tick;
  onMount(async () => {
    refreshStatus();
    poll = setInterval(refreshStatus, 3000);
    tick = setInterval(() => (now = Date.now()), 500);
    try {
      timezones = await fetchTimezones();
    } catch (err) {
      console.warn("Could not load timezone list", err);
    }
  });
  onDestroy(() => {
    clearInterval(poll);
    clearInterval(tick);
  });
</script>

<div class="w-full relative flex flex-col gap-y-6 overflow-hidden rounded-md border border-zinc-200 dark:border-zinc-900 bg-white/50 dark:bg-black/30 px-4 py-5 sm:px-6 sm:py-6">
  <div class="flex flex-col gap-y-2">
    <div class="flex flex-row justify-between items-center mb-2">
      <div class="truncate text-lg font-medium text-zinc-800 dark:text-zinc-300">Clock</div>
      <div class="flex items-center gap-x-2 text-xs">
        {#if saving}<span class="text-zinc-500">Saving…</span>{/if}
        {#if status}
          <span class={`rounded-full px-2 py-0.5 font-medium ${status.synced ? "bg-emerald-100 text-emerald-700 dark:bg-emerald-900/40 dark:text-emerald-400" : "bg-yellow-100 text-yellow-700 dark:bg-yellow-900/40 dark:text-yellow-400"}`}>
            {status.synced ? "Time synced" : status.wifi ? "Syncing NTP…" : "Waiting for WiFi"}
          </span>
        {/if}
      </div>
    </div>
    <hr class="border-zinc-200 dark:border-zinc-900" />
  </div>

  <div class="flex flex-row items-baseline justify-between gap-x-3">
    <div class="font-mono text-3xl tabular-nums text-zinc-900 dark:text-zinc-100">
      {deviceTime ?? "--:--:--"}
    </div>
    <div class="text-right text-xs text-zinc-500 dark:text-zinc-400">
      <div>{clock.timezone ?? ""}{status?.abbrev ? ` (${status.abbrev})` : ""}</div>
      <div class="font-mono">{clock.posix ?? ""}</div>
    </div>
  </div>

  {#if error}
    <div class="text-sm text-red-600">{error}</div>
  {/if}

  <div class="flex flex-row gap-x-3 justify-between" title="Overlay the clock on the display. Also available from the on-device menu.">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Show clock</div>
    <Toggle checked={clock.enabled} on:change={(e) => apply({ enabled: e.detail })} />
  </div>

  <div class="flex flex-row gap-x-3 justify-between" title="Off shows 12-hour time with an AM/PM marker.">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">24-hour format</div>
    <Toggle checked={clock.format24h} on:change={(e) => apply({ format24h: e.detail })} />
  </div>

  {#if clock.format24h === false}
    <div class="flex flex-row gap-x-3 justify-between" title="Show the small AM/PM marker under the minutes.">
      <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Show AM/PM</div>
      <Toggle checked={clock.meridiem ?? true} on:change={(e) => apply({ meridiem: e.detail })} />
    </div>
  {/if}

  <div class="flex flex-row gap-x-3 justify-between" title="Outline digits in black so they stay readable over the aquarium and other modes.">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Black border</div>
    <Toggle checked={clock.outline} on:change={(e) => apply({ outline: e.detail })} />
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between" title="Animation played when a digit changes.">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Digit transition</div>
    <div>
      <select class={inputClass} value={clock.effect} on:change={(e) => apply({ effect: Number(e.target.value) })}>
        {#each EFFECTS as label, i}<option value={i}>{label}</option>{/each}
      </select>
    </div>
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between" title="Show HH:MM on one line, or hours stacked above minutes.">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Layout</div>
    <div>
      <select class={inputClass} value={clock.layout ?? 0} on:change={(e) => apply({ layout: Number(e.target.value) })}>
        {#each LAYOUTS as label, i}<option value={i}>{label}</option>{/each}
      </select>
    </div>
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Position</div>
    <div>
      <select class={inputClass} value={clock.position} on:change={(e) => apply({ position: Number(e.target.value) })}>
        {#each POSITIONS as label, i}<option value={i}>{label}</option>{/each}
      </select>
    </div>
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Size</div>
    <div>
      <select class={inputClass} value={clock.size} on:change={(e) => apply({ size: Number(e.target.value) })}>
        {#each SIZES as label, i}<option value={i}>{label}</option>{/each}
      </select>
    </div>
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Color</div>
    <div>
      <select class={inputClass} value={clock.color} on:change={(e) => apply({ color: Number(e.target.value) })}>
        {#each COLORS as label, i}<option value={i}>{label}</option>{/each}
      </select>
    </div>
  </div>

  {#if clock.color === 4}
    <div class="flex flex-row items-center gap-x-3 justify-between" title="Digits use this colour, easing slightly deeper toward the bottom.">
      <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Digit color</div>
      <div class="flex items-center gap-x-2">
        <span class="font-mono text-xs uppercase text-zinc-500 dark:text-zinc-400">{customHex}</span>
        <input
          type="color"
          class="h-8 w-12 cursor-pointer rounded-md border border-zinc-200 bg-transparent p-0.5 dark:border-zinc-800"
          value={customHex}
          on:change={(e) => apply({ customColor: e.target.value.toUpperCase() })}
        />
      </div>
    </div>
  {/if}

  <hr class="border-zinc-200 dark:border-zinc-900" />

  <div class="flex flex-row gap-x-3 justify-between" title="Look up the timezone from this network's public IP address. Daylight saving is handled automatically.">
    <div class="flex flex-col">
      <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Detect timezone automatically</div>
      {#if clock.autoTimezone && status?.detect && detectLabel[status.detect]}
        <div class="text-xs text-zinc-500 dark:text-zinc-400">
          {detectLabel[status.detect]}{status.detectSource ? ` via ${status.detectSource}` : ""}
        </div>
      {/if}
    </div>
    <Toggle checked={clock.autoTimezone} on:change={(e) => apply(e.detail ? { autoTimezone: true } : { autoTimezone: false, timezone: clock.timezone })} />
  </div>

  <div class="flex flex-row items-center gap-x-3 justify-between">
    <div class="truncate text-sm font-medium text-zinc-800 dark:text-zinc-300">Timezone</div>
    <div class="flex items-center gap-x-2">
      {#if clock.autoTimezone}
        <button type="button" on:click={() => apply({ autoTimezone: true, detect: true })} class="whitespace-nowrap text-xs font-medium text-emerald-600 hover:underline">Detect again</button>
      {/if}
      <select
        class={inputClass}
        value={clock.timezone}
        disabled={clock.autoTimezone || !timezones.length}
        on:change={(e) => apply({ autoTimezone: false, timezone: e.target.value })}
      >
        {#if !timezones.includes(clock.timezone)}
          <option value={clock.timezone}>{clock.timezone}</option>
        {/if}
        {#each groups as [region, names]}
          <optgroup label={region}>
            {#each names as name}<option value={name}>{name.replace(/_/g, " ")}</option>{/each}
          </optgroup>
        {/each}
      </select>
    </div>
  </div>

  {#if browserZone && timezones.includes(browserZone) && (clock.autoTimezone || clock.timezone !== browserZone)}
    <div class="flex justify-end -mt-3">
      <button type="button" on:click={() => apply({ autoTimezone: false, timezone: browserZone })} class="text-xs font-medium text-emerald-600 hover:underline">
        Use this browser's timezone ({browserZone})
      </button>
    </div>
  {/if}
</div>
