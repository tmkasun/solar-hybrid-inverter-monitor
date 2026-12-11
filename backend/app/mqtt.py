import asyncio
import logging

import aiomqtt

from .state import BmsState, TOPIC

logger = logging.getLogger(__name__)


async def mqtt_loop(state: BmsState):
    settings = state.settings
    while True:
        try:
            async with aiomqtt.Client(
                hostname=settings.mqtt_host,
                port=settings.mqtt_port,
                username=settings.mqtt_username,
                password=settings.mqtt_password,
                identifier="jkbms-backend",
                clean_session=True,
            ) as client:

                async def publish(payload: bytes):
                    await client.publish(TOPIC + "cmd", payload, qos=1, retain=False)

                state.publisher = publish
                await state.broker_status(True)
                # Subscribe to retained health before binary traffic. Clean sessions avoid
                # queuing commands or ACKs across reconnects.
                await client.subscribe(
                    [
                        ("jkbms/bridge/status", 1),
                        (TOPIC + "status", 1),
                        (TOPIC + "telemetry", 0),
                        (TOPIC + "ack", 1),
                    ]
                )
                logger.info("Connected to MQTT broker")
                async for message in client.messages:
                    await state.receive(
                        str(message.topic), bytes(message.payload), message.retain
                    )
        except aiomqtt.MqttError:
            logger.warning("MQTT disconnected; retrying in 2 seconds")
        finally:
            state.publisher = None
            await state.broker_status(False)
        await asyncio.sleep(2)
