"""Narrow, checked fixes for the pinned AsyncMqttClient 0.9.0 transport."""


def replace_checked(source, old, new):
    if new in source:
        return source
    if source.count(old) != 1:
        raise RuntimeError("AsyncMqttClient source changed; review compatibility patch")
    return source.replace(old, new, 1)


def patch_source(source):
    source = replace_checked(
        source,
        """      _sent += willSend;
      (void)realSent;
      _client.send();
      _lastClientActivity = millis();
      _lastPingRequestTime = 0;""",
        """      // jkbms: retry bytes rejected by TCP instead of corrupting the stream.
      if (realSent == 0) break;
      _sent += std::min(realSent, willSend);
      _client.send();
      _lastClientActivity = millis();
      // Only PINGRESP clears an outstanding ping, not an unrelated write.""",
    )
    # _addBack can send and delete a QoS 0 packet before returning. The async
    # callback task can also release QoS 1 packets while the caller resumes.
    for packet_type in ("SubscribeOutPacket", "UnsubscribeOutPacket", "PublishOutPacket"):
        constructor = {
            "SubscribeOutPacket": "topic, qos",
            "UnsubscribeOutPacket": "topic",
            "PublishOutPacket": "topic, qos, retain, payload, length",
        }[packet_type]
        prefix = f"new AsyncMqttClientInternals::{packet_type}({constructor});"
        source = replace_checked(
            source,
            prefix + "\n  _addBack(msg);\n  return msg->packetId();",
            prefix + "\n  const uint16_t packetId = msg->packetId(); // jkbms: save before enqueue\n"
            "  _addBack(msg);\n  return packetId;",
        )
    source = replace_checked(
        source,
        """void AsyncMqttClient::_onPubAck(uint16_t packetId) {
  _freeCurrentParsedPacket();
  if (_head && _head->packetId() == packetId) {
    _head->release();
    log_i("PUB released");
  }

  for (auto callback : _onPublishUserCallbacks) callback(packetId);
}""",
        """void AsyncMqttClient::_onPubAck(uint16_t packetId) {
  _freeCurrentParsedPacket();
  // jkbms: the application task also modifies this queue.
  SEMAPHORE_TAKE();
  if (_head && _head->packetId() == packetId) {
    _head->release();
    log_i("PUB released");
  }
  SEMAPHORE_GIVE();

  for (auto callback : _onPublishUserCallbacks) callback(packetId);
  _handleQueue(); // Flush telemetry and command ACKs as soon as the head releases.
}""",
    )
    return source


def patch_tcp_source(source):
    # AsyncTCP 1.1.1 ignores close(true)'s argument. Graceful close can leave
    # queued CONNECT/data bytes alive after MQTT starts a replacement session.
    return replace_checked(
        source,
        """void AsyncClient::close(bool now){
    if(_pcb){""",
        """void AsyncClient::close(bool now){
    // jkbms: a forced MQTT reconnect must discard the old TCP session.
    if(now && _pcb){
        tcp_arg(_pcb, NULL);
        tcp_sent(_pcb, NULL);
        tcp_recv(_pcb, NULL);
        tcp_err(_pcb, NULL);
        tcp_poll(_pcb, NULL, 0);
        _tcp_clear_events(this);
        _tcp_abort(_pcb, _closed_slot);
        _pcb = NULL;
        if(_discard_cb) _discard_cb(_discard_cb_arg, this);
        return;
    }
    if(_pcb){""",
    )
