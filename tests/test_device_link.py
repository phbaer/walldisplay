"""Exercise device consolidation against Home Assistant's real registries."""
import asyncio
import pytest
from types import SimpleNamespace
from unittest.mock import AsyncMock
from unittest.mock import patch

from homeassistant.core import HomeAssistant
from homeassistant.config_entries import ConfigEntry
from homeassistant.helpers import device_registry as dr, entity_registry as er

from custom_components.walldisplay_sync.config_flow import OPTIONS_MENU_OPTIONS, WallDisplayOptionsFlow
from custom_components.walldisplay_sync.device import async_setup_device_link
from custom_components.walldisplay_sync.runtime import WallDisplayRuntime


@pytest.mark.parametrize("discovery_first", [True, False])
def test_device_migration_preserves_mqtt_uuid_and_entity_ids(tmp_path, discovery_first):
    async def run():
        hass = HomeAssistant(str(tmp_path))
        entries = {}
        for domain in ('mqtt', 'walldisplay_sync', 'other'):
            entry = ConfigEntry(domain=domain, title=domain, unique_id='panel/test', version=1,
                                minor_version=1, data={}, options={}, source='user',
                                discovery_keys={}, subentries_data=[])
            entries[entry.entry_id] = entry
        hass.config_entries = SimpleNamespace(
            async_wait_initialized=AsyncMock(),
            async_get_entry=entries.get,
            async_entries=lambda domain=None: [e for e in entries.values() if domain is None or e.domain == domain],
        )
        mqtt_entry, entry, other_entry = entries.values()
        entry.runtime_data = WallDisplayRuntime(hass, 'panel/test', 'Panel', 'panel/test')
        dr.async_setup(hass)
        await dr.async_load(hass)
        await er.async_load(hass)
        devices, entities = dr.async_get(hass), er.async_get(hass)
        with patch.object(devices, 'async_schedule_save'), patch.object(entities, 'async_schedule_save'):
            def create_target():
                return devices.async_get_or_create(config_entry_id=mqtt_entry.entry_id,
                                                    identifiers=entry.runtime_data.device_identifiers, name='Panel')
            target = create_target() if discovery_first else None
            legacy = devices.async_get_or_create(config_entry_id=entry.entry_id,
                                                 identifiers={('walldisplay_sync', 'panel/test')}, name='Legacy')
            duplicate = devices.async_get_or_create(config_entry_id=entry.entry_id,
                                                    identifiers=entry.runtime_data.device_identifiers, name='Duplicate')
            native = entities.async_get_or_create('button', 'walldisplay_sync', 'panel/test_wake',
                                                  config_entry=entry, device_id=legacy.id)
            disabled = entities.async_get_or_create('sensor', 'walldisplay_sync', 'panel/test_hostname',
                                                    config_entry=entry, device_id=duplicate.id,
                                                    disabled_by=er.RegistryEntryDisabler.USER)
            if target is None:
                async_setup_device_link(hass, entry)
                assert devices.async_get(legacy.id) is not None
                assert entities.async_get(native.entity_id).device_id == legacy.id
                target = create_target()
            mqtt_entity = entities.async_get_or_create('sensor', 'mqtt', 'panel_ip',
                                                       config_entry=mqtt_entry, device_id=target.id)
            devices.async_update_device(target.id, name_by_user='My physical panel')
            target_id = target.id
            entity_ids = [native.entity_id, disabled.entity_id, mqtt_entity.entity_id]
            async_setup_device_link(hass, entry)
            await hass.async_block_till_done()
            assert devices.async_get(legacy.id) is None
            assert devices.async_get(duplicate.id) is None
            assert devices.async_get(target_id).name_by_user == 'My physical panel'
            for entity_id in entity_ids: assert entities.async_get(entity_id).device_id == target_id
            assert entities.async_get(disabled.entity_id).disabled_by == er.RegistryEntryDisabler.USER
            # Repeated setup is safe and never creates a new device UUID.
            async_setup_device_link(hass, entry)
            await hass.async_block_till_done()
            assert devices.async_get(target_id) is not None
            # Device arriving after native entities must also trigger linking.
            late = entities.async_get_or_create('event', 'walldisplay_sync', 'panel/test_grid', config_entry=entry)
            await hass.async_block_till_done()
            assert entities.async_get(late.entity_id).device_id == target_id
            # Do not remove a legacy device which still holds another integration's entity.
            guarded = devices.async_get_or_create(config_entry_id=entry.entry_id,
                                                  identifiers={('walldisplay_sync', 'protected')})
            foreign = entities.async_get_or_create('sensor', 'other', 'foreign',
                                                   config_entry=other_entry, device_id=guarded.id)
            devices.async_update_device(guarded.id, new_identifiers={('walldisplay_sync', 'panel/test')})
            await hass.async_block_till_done()
            assert devices.async_get(guarded.id) is not None
            assert entities.async_get(foreign.entity_id).device_id == guarded.id
    asyncio.run(run())


def test_configure_menu_links_to_the_mqtt_device(tmp_path):
    async def run():
        hass = HomeAssistant(str(tmp_path))
        mqtt_entry, entry = (
            ConfigEntry(domain=domain, title=domain, unique_id=domain, version=1, minor_version=1,
                        data={'panel_topic': 'wd/Test/'}, options={}, source='user',
                        discovery_keys={}, subentries_data=[])
            for domain in ('mqtt', 'walldisplay_sync'))
        entries = {e.entry_id: e for e in (mqtt_entry, entry)}
        hass.config_entries = SimpleNamespace(
            async_wait_initialized=AsyncMock(),
            async_get_entry=entries.get, async_get_known_entry=entries.__getitem__,
            async_entries=lambda domain=None: [e for e in entries.values() if domain is None or e.domain == domain])
        dr.async_setup(hass)
        await dr.async_load(hass)
        devices = dr.async_get(hass)
        flow = WallDisplayOptionsFlow()
        flow.hass, flow.handler, flow.flow_id = hass, entry.entry_id, 'flow'
        with patch.object(devices, 'async_schedule_save'):
            result = await flow.async_step_init()
            assert result['step_id'] == 'configure_no_device'
            assert result['menu_options'] == OPTIONS_MENU_OPTIONS
            # The firmware announces the topic without a trailing slash.
            device = devices.async_get_or_create(
                config_entry_id=mqtt_entry.entry_id,
                identifiers=WallDisplayRuntime(hass, 'wd/Test', 'Panel', 'wd/Test').device_identifiers)
            result = await flow.async_step_configure()
        assert result['step_id'] == 'configure'
        assert result['menu_options'] == OPTIONS_MENU_OPTIONS
        assert result['description_placeholders'] == {'device_url': f'/config/devices/device/{device.id}'}
    asyncio.run(run())


def test_configure_saves_each_part_when_submitted():
    """Closing the dialog after a part was saved must not lose it."""
    async def run():
        entry = ConfigEntry(domain='walldisplay_sync', title='wd/test', unique_id='wd/test', version=2, minor_version=1,
                            data={'panel_topic': 'wd/test', 'panel_name': 'Test'}, options={}, source='user',
                            discovery_keys={}, subentries_data=[])
        saved = []
        flow = WallDisplayOptionsFlow()
        flow.handler, flow.flow_id = entry.entry_id, 'flow'
        flow.hass = SimpleNamespace(config_entries=SimpleNamespace(
            async_get_known_entry=lambda _entry_id: entry,
            async_update_entry=lambda target, options: saved.append((target, options))))
        with patch('custom_components.walldisplay_sync.config_flow.async_find_panel_device', return_value=None):
            result = await flow.async_step_init()
            assert 'finish' not in result['menu_options'] and not saved

            form = await flow.async_step_footer()
            assert form['last_step'] is False
            await flow.async_step_footer({'footer_count': '1'})
            assert not saved  # only the count was chosen; nothing to save yet
            result = await flow.async_step_footer_fields({'button_1': {'footer1_label': 'Light', 'footer1_icon': 'none'}})
            assert result['type'] == 'menu'
            assert saved[-1][0] is entry and saved[-1][1]['footer1_label'] == 'Light'

            await flow.async_step_grid({'button_1': {'grid1_label': 'Scene', 'grid1_icon': 'none'}})
            assert (saved[-1][1]['footer1_label'], saved[-1][1]['grid1_label']) == ('Light', 'Scene')
            assert len(saved) == 2

            # Invalid input and another panel's topic are reported in the form and not saved.
            result = await flow.async_step_pages({'page1': 'weather', 'page2': 'weather'})
            assert result['errors'] == {'base': 'invalid_pages'}
            result = await flow.async_step_basic({'panel_topic': 'wd/other', 'panel_name': 'Test'})
            assert result['step_id'] == 'basic' and result['errors'] == {'panel_topic': 'panel_topic_fixed'}
            assert len(saved) == 2
            await flow.async_step_basic({'panel_topic': 'wd/test', 'panel_name': 'Renamed'})
            assert saved[-1][1]['panel_name'] == 'Renamed' and saved[-1][1]['panel_topic'] == 'wd/test'
    asyncio.run(run())
