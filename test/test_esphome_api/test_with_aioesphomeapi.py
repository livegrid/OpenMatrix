#!/usr/bin/env python3
"""End-to-end integration test against Home Assistant's real aioesphomeapi client."""

import asyncio
import math
import subprocess
import sys

from aioesphomeapi import (
    APIClient,
    ButtonInfo,
    EntityCategory,
    LightInfo,
    LightState,
    SelectInfo,
    SelectState,
    SensorInfo,
    SensorState,
    SensorStateClass,
    SwitchInfo,
    SwitchState,
    TextInfo,
    TextMode,
    TextState,
)


async def wait_until(predicate, timeout: float = 3.0) -> None:
    deadline = asyncio.get_running_loop().time() + timeout
    while True:
        if predicate():
            return
        if asyncio.get_running_loop().time() >= deadline:
            raise TimeoutError("Timed out waiting for expected state update")
        await asyncio.sleep(0.02)


async def run_test(binary_path: str) -> None:
    proc = subprocess.Popen(
        [binary_path, "--port", "0", "--sensor-interval-ms", "50"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    assert proc.stdout is not None and proc.stdin is not None

    try:
        ready_line = proc.stdout.readline().strip()
        assert ready_line.startswith("READY "), f"Unexpected startup output: {ready_line!r}"
        port = int(ready_line.split()[1])

        client = APIClient("127.0.0.1", port, None)
        await client.connect(login=True)

        info = await client.device_info()
        assert info.name == "livegrid-a1b2c3", info
        assert info.friendly_name == "Livegrid Test", info
        assert info.mac_address == "AA:BB:CC:DD:EE:FF", info
        assert info.model == "Livegrid 78x78", info
        assert info.manufacturer == "Livegrid", info
        assert info.project_name == "Livegrid.OpenMatrix 78x78", info
        assert info.project_version == "2.4.2", info
        assert info.esphome_version == "2025.5.0", info
        assert info.webserver_port == 80, info
        assert info.uses_password is False, info

        entities, services = await client.list_entities_services()
        assert len(services) == 0
        by_oid = {e.object_id: e for e in entities}

        expected_oids = {
            "display",
            "mode",
            "effect",
            "image",
            "display_text",
            "text_size",
            "auto_brightness",
            "dark_auto_power",
            "show_text_automatically",
            "temperature",
            "humidity",
            "co2",
            "ambient_light",
            "aquarium_demo",
            "restart",
        }
        assert set(by_oid.keys()) == expected_oids, f"Mismatch: {set(by_oid.keys())}"

        light = by_oid["display"]
        assert isinstance(light, LightInfo)
        assert light.name == "Display"
        assert "Aquarium" in light.effects and "Flock" in light.effects and "DMX" in light.effects

        mode_sel = by_oid["mode"]
        assert isinstance(mode_sel, SelectInfo)
        assert mode_sel.options == ["Aquarium", "Effect", "Image", "Text", "DMX"]

        eff_sel = by_oid["effect"]
        assert isinstance(eff_sel, SelectInfo)
        assert eff_sel.options == ["Noise", "Snake", "Flock", "Game of Life", "LSystem"]

        img_sel = by_oid["image"]
        assert isinstance(img_sel, SelectInfo)
        assert img_sel.options == ["Hut.gif", "Underwater.gif"]

        txt = by_oid["display_text"]
        assert isinstance(txt, TextInfo)
        assert txt.min_length == 0 and txt.max_length == 255
        assert txt.mode == TextMode.TEXT

        tsize = by_oid["text_size"]
        assert isinstance(tsize, SelectInfo)
        assert tsize.entity_category == EntityCategory.CONFIG
        assert tsize.options == ["Small", "Medium", "Large"]

        assert isinstance(by_oid["auto_brightness"], SwitchInfo)
        assert isinstance(by_oid["dark_auto_power"], SwitchInfo)
        assert by_oid["dark_auto_power"].entity_category == EntityCategory.CONFIG
        assert isinstance(by_oid["show_text_automatically"], SwitchInfo)

        temp_info = by_oid["temperature"]
        assert isinstance(temp_info, SensorInfo)
        assert temp_info.device_class == "temperature"
        assert temp_info.unit_of_measurement == "°C"
        assert temp_info.state_class == SensorStateClass.MEASUREMENT
        assert temp_info.accuracy_decimals == 1

        hum_info = by_oid["humidity"]
        assert isinstance(hum_info, SensorInfo)
        assert hum_info.device_class == "humidity"
        assert hum_info.unit_of_measurement == "%"

        co2_info = by_oid["co2"]
        assert isinstance(co2_info, SensorInfo)
        assert co2_info.device_class == "carbon_dioxide"
        assert co2_info.unit_of_measurement == "ppm"

        lux_info = by_oid["ambient_light"]
        assert isinstance(lux_info, SensorInfo)
        assert lux_info.device_class == "illuminance"
        assert lux_info.unit_of_measurement == "lx"

        assert isinstance(by_oid["aquarium_demo"], ButtonInfo)
        assert isinstance(by_oid["restart"], ButtonInfo)
        assert by_oid["restart"].device_class == "restart"
        assert by_oid["restart"].entity_category == EntityCategory.CONFIG

        states = {}

        def on_state(st):
            states[st.key] = st

        client.subscribe_states(on_state)

        # Wait for all 13 stateful entities
        await wait_until(lambda: len(states) == 13)
        assert isinstance(states[light.key], LightState)
        assert states[light.key].state is True
        assert round(states[light.key].brightness * 255) == 200
        assert states[light.key].effect == "Aquarium"
        assert math.isclose(states[temp_info.key].state, 22.5, abs_tol=0.01)

        # Test Light command (brightness + effect) -> flips auto_brightness off & mode to Effect
        client.light_command(light.key, state=True, brightness=0.5, effect="Flock")
        await wait_until(
            lambda: states[light.key].effect == "Flock"
            and states[by_oid["auto_brightness"].key].state is False
            and states[mode_sel.key].state == "Effect"
            and states[eff_sel.key].state == "Flock"
        )
        assert round(states[light.key].brightness * 255) == 128

        # Test Select Image
        client.select_command(img_sel.key, "Underwater.gif")
        await wait_until(
            lambda: states[img_sel.key].state == "Underwater.gif"
            and states[mode_sel.key].state == "Image"
        )

        # Test Switch show_text_automatically + Text command
        show_sw = by_oid["show_text_automatically"]
        client.switch_command(show_sw.key, True)
        await wait_until(lambda: states[show_sw.key].state is True)

        client.text_command(txt.key, "CO2: 420 ppm")
        await wait_until(
            lambda: states[txt.key].state == "CO2: 420 ppm"
            and states[mode_sel.key].state == "Text"
        )

        # Test Select Text Size
        client.select_command(tsize.key, "Large")
        await wait_until(lambda: states[tsize.key].state == "Large")

        # Test Button command
        client.button_command(by_oid["aquarium_demo"].key)
        await asyncio.sleep(0.05)
        proc.stdin.write("status\n")
        proc.stdin.flush()
        status_line = proc.stdout.readline().strip()
        assert status_line == "STATUS demo=1", status_line

        # Test live sensor push from device -> HA
        proc.stdin.write("sensor 24.5 52 800 320.0\n")
        proc.stdin.flush()
        await wait_until(
            lambda: math.isclose(states[temp_info.key].state, 24.5, abs_tol=0.01)
            and math.isclose(states[hum_info.key].state, 52.0, abs_tol=0.1)
            and math.isclose(states[co2_info.key].state, 800.0, abs_tol=0.5)
            and math.isclose(states[lux_info.key].state, 320.0, abs_tol=0.1)
        )

        await client.disconnect()
        proc.stdin.write("quit\n")
        proc.stdin.flush()
        rc = proc.wait(timeout=3)
        assert rc == 0, f"Mock server exited with {rc}"
        print("aioesphomeapi end-to-end integration test passed!")
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=3)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <path-to-run_mock_server>")
        sys.exit(2)
    asyncio.run(run_test(sys.argv[1]))
