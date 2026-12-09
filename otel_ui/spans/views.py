import json
from datetime import datetime
from django.http import JsonResponse
from django.views.decorators.csrf import csrf_exempt
from django.views.generic import ListView, DetailView
from .models import Span, SpanEvent, LogRecord

# Вспомогательная функция для парсинга OTLP-атрибутов
def parse_attributes(otel_attrs):
    result = {}
    for attr in otel_attrs:
        key = attr.get('key')
        value_dict = attr.get('value', {})
        # OTLP JSON может содержать разные типы, берем первый доступный
        val = next(iter(value_dict.values()), None)
        if isinstance(val, dict) and 'stringValue' in val:
             val = val['stringValue']
        result[key] = val
    return result

# Эндпоинт для приема спанов от OTel Collector
@csrf_exempt
def receive_traces(request):
    print("!!! DJANGO ПОЛУЧИЛ ЗАПРОС:", request.method, request.path)
    print("!!! Content-Type:", request.content_type)
    print("!!! Body length:", len(request.body))
    
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)
    try:
        data = json.loads(request.body)
        print("!!! Успешно распарсен JSON, ключи:", list(data.keys()))
        data = json.loads(request.body)
        # OTLP JSON имеет глубокую вложенность: resourceSpans -> scopeSpans -> spans
        for resource_span in data.get('resourceSpans', []):
            for scope_span in resource_span.get('scopeSpans', []):
                for span_data in scope_span.get('spans', []):
                    trace_id = span_data.get('traceId')
                    span_id = span_data.get('spanId')
                    name = span_data.get('name')
                    
                    # Время в OTLP передается в наносекундах
                    start_time_ns = int(span_data.get('startTimeUnixNano', 0))
                    end_time_ns = int(span_data.get('endTimeUnixNano', 0))
                    
                    start_dt = datetime.fromtimestamp(start_time_ns / 1e9)
                    end_dt = datetime.fromtimestamp(end_time_ns / 1e9) if end_time_ns else None

                    attributes = parse_attributes(span_data.get('attributes', []))

                    # Создаем или обновляем спан
                    span_obj, created = Span.objects.update_or_create(
                        span_id=span_id,
                        defaults={
                            'trace_id': trace_id,
                            'name': name,
                            'start_time': start_dt,
                            'end_time': end_dt,
                            'attributes': attributes
                        }
                    )

                    # Обрабатываем события внутри спана
                    for event_data in span_data.get('events', []):
                        event_time_ns = int(event_data.get('timeUnixNano', 0))
                        event_dt = datetime.fromtimestamp(event_time_ns / 1e9)
                        event_attrs = parse_attributes(event_data.get('attributes', []))
                        
                        # Используем get_or_create, чтобы избежать дубликатов при повторной отправке
                        SpanEvent.objects.get_or_create(
                            span=span_obj,
                            name=event_data.get('name'),
                            time=event_dt,
                            defaults={'attributes': event_attrs}
                        )

        return JsonResponse({"status": "success"}, status=200)
    except Exception as e:
        print(f"Error parsing OTLP: {e}")
        return JsonResponse({"error": str(e)}, status=400)

# Вьюха для отображения списка спанов
class SpanListView(ListView):
    model = Span
    template_name = 'spans/span_list.html'
    context_object_name = 'spans'
    ordering = ['-start_time'] # Сначала новые

# Вьюха для детальной страницы спана
class SpanDetailView(DetailView):
    model = Span
    template_name = 'spans/span_detail.html'
    context_object_name = 'span'

@csrf_exempt
def receive_logs(request):
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)

    try:
        data = json.loads(request.body)
        # OTLP JSON для логов: resourceLogs -> scopeLogs -> logRecords
        for resource_log in data.get('resourceLogs', []):
            for scope_log in resource_log.get('scopeLogs', []):
                for log_data in scope_log.get('logRecords', []):
                    time_ns = int(log_data.get('timeUnixNano', 0))
                    timestamp = datetime.fromtimestamp(time_ns / 1e9)
                    
                    severity = log_data.get('severityText', 'INFO')
                    
                    # Тело лога обычно передается в виде stringValue
                    body_dict = log_data.get('body', {})
                    body = body_dict.get('stringValue', '')
                    
                    attributes = parse_attributes(log_data.get('attributes', []))

                    LogRecord.objects.create(
                        timestamp=timestamp,
                        severity=severity,
                        body=body,
                        attributes=attributes
                    )
        return JsonResponse({"status": "success"}, status=200)
    except Exception as e:
        print(f"Error parsing Logs OTLP: {e}")
        return JsonResponse({"error": str(e)}, status=400)

class LogListView(ListView):
    model = LogRecord
    template_name = 'spans/log_list.html'
    context_object_name = 'logs'
    ordering = ['-timestamp']
