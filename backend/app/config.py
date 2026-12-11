from dataclasses import dataclass
import os


@dataclass(frozen=True)
class Settings:
    database_path: str = os.getenv("DATABASE_PATH", "data/jkbms.db")
    mqtt_host: str = os.getenv("MQTT_HOST", "localhost")
    mqtt_port: int = int(os.getenv("MQTT_PORT", "1883"))
    mqtt_username: str | None = os.getenv("MQTT_USERNAME") or None
    mqtt_password: str | None = os.getenv("MQTT_PASSWORD") or None
    admin_password_hash: str = os.getenv("ADMIN_PASSWORD_HASH", "")
    secure_cookies: bool = os.getenv("SECURE_COOKIES", "false").lower() == "true"
    sample_seconds: float = float(os.getenv("DB_SAMPLE_SECONDS", "20"))
    stale_seconds: float = float(os.getenv("TELEMETRY_STALE_SECONDS", "10"))
    log_level: str = os.getenv("LOG_LEVEL", "INFO").upper()

    def __post_init__(self):
        if not 15 <= self.sample_seconds <= 30:
            raise ValueError("DB_SAMPLE_SECONDS must be between 15 and 30")
        if self.stale_seconds <= 0:
            raise ValueError("TELEMETRY_STALE_SECONDS must be positive")


settings = Settings()
