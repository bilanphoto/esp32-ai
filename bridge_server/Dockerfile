FROM python:3.11-slim

WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt

COPY server.py ui.html ./
RUN mkdir -p /app/ota

ENV BRIDGE_HOST=0.0.0.0
ENV PORT=8765
EXPOSE 8765

CMD ["python", "server.py"]
