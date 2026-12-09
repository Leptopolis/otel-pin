from django.db import models

class Span(models.Model):
    trace_id = models.CharField(max_length=64, db_index=True)
    span_id = models.CharField(max_length=64, unique=True)
    name = models.CharField(max_length=255)
    start_time = models.DateTimeField()
    end_time = models.DateTimeField(null=True, blank=True)
    attributes = models.JSONField(default=dict)

    def __str__(self):
        return f"{self.name} ({self.span_id[:8]})"

    @property
    def func_name(self):
        return self.attributes.get("memory.function", "Unknown")

class SpanEvent(models.Model):
    span = models.ForeignKey(Span, on_delete=models.CASCADE, related_name='events')
    name = models.CharField(max_length=255)
    time = models.DateTimeField()
    attributes = models.JSONField(default=dict)

    class Meta:
        ordering = ['time']

    def __str__(self):
        return f"{self.name} at {self.time}"

    @property
    def mem_symbol(self):
        return self.attributes.get("memory.symbol", "<mem>")

    @property
    def mem_value(self):
        return self.attributes.get("memory.value", 0)

# Модель для логов (добавлена)
class LogRecord(models.Model):
    timestamp = models.DateTimeField()
    severity = models.CharField(max_length=50)
    body = models.TextField()
    attributes = models.JSONField(default=dict)

    def __str__(self):
        return f"{self.severity} - {self.body} at {self.timestamp}"

    # Удобные свойства для вывода в HTML (аналогично SpanEvent)
    @property
    def func_name(self):
        return self.attributes.get("memory.function", "Unknown")

    @property
    def mem_symbol(self):
        return self.attributes.get("memory.symbol", "<mem>")

    @property
    def mem_addr(self):
        addr = self.attributes.get("memory.address", 0)
        return hex(int(addr)) if addr else "0x0"

    @property
    def mem_val(self):
        return self.attributes.get("memory.value", "")