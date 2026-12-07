from django.db import models

class Span(models.Model):
    trace_id = models.CharField(max_length=64, db_index=True)
    span_id = models.CharField(max_length=64, unique=True)
    name = models.CharField(max_length=255)
    start_time = models.DateTimeField()
    end_time = models.DateTimeField(null=True, blank=True)
    attributes = models.JSONField(default=dict) # Атрибуты спана (имя функции, thread_id)

    def __str__(self):
        return f"{self.name} ({self.span_id[:8]})"

class SpanEvent(models.Model):
    span = models.ForeignKey(Span, on_delete=models.CASCADE, related_name='events')
    name = models.CharField(max_length=255)
    time = models.DateTimeField()
    attributes = models.JSONField(default=dict) # Адрес, значение, размер

    class Meta:
        ordering = ['time']

    def __str__(self):
        return f"{self.name} at {self.time}"