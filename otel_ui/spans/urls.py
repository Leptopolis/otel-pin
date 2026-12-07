from django.urls import path
from . import views

urlpatterns = [
    path('', views.SpanListView.as_view(), name='span-list'),
    path('span/<str:pk>/', views.SpanDetailView.as_view(), name='span-detail'),
    path('v1/traces', views.receive_traces, name='receive-traces'), # Эндпоинт для Collector
]