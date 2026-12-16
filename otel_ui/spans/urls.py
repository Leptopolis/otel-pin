from django.urls import path
from . import views

urlpatterns = [
    path('', views.SpanListView.as_view(), name='span-list'),
    path('span/<str:pk>/', views.SpanDetailView.as_view(), name='span-detail'),
    path('logs/', views.LogListView.as_view(), name='log-list'),

    path('variables/', views.VariableListView.as_view(), name='variable-list'),
    path('variables/<path:variable_name>/', views.VariableDetailView.as_view(), name='variable-detail'),

    # Новые простые JSON-эндпоинты (вместо OTLP)
    path('api/ingest/span/', views.receive_span, name='ingest-span'),
    path('api/ingest/logs/', views.receive_logs_batch, name='ingest-logs'),
]