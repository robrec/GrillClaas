FROM python:3-alpine
RUN apk add --no-cache openssl tzdata \
 && pip install --no-cache-dir "aiohttp>=3.9,<4"
WORKDIR /app
COPY app/ /app/
ENV TZ=Europe/Berlin GRILLCLAAS_DATA=/data PYTHONUNBUFFERED=1
VOLUME /data
EXPOSE 443 8088
CMD ["python", "/app/server.py"]
