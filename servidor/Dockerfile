# Servidor central do porteiro (MVP): FastAPI + ONNX Runtime + ponte MQTT. Sem PyTorch.
FROM python:3.12-slim
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY modelos/ modelos/
COPY s1/ s1/
COPY central/ central/
RUN chmod -R a+rX /app
ENV CENTRAL_DADOS=/dados PYTHONUNBUFFERED=1
VOLUME /dados
EXPOSE 8090
CMD ["uvicorn", "central.app:app", "--host", "127.0.0.1", "--port", "8090", "--proxy-headers"]
