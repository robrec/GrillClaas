idf_component_register(
  SRCS "main.c" "gc_protocol.c" "gc_config.c" "gc_state.c" "gc_device.c" "gc_net.c" "gc_api.c" "gc_ble.c"
  INCLUDE_DIRS "."
  EMBED_FILES "certs/servercert.pem" "certs/prvtkey.pem" "web/index.html.gz"
  REQUIRES esp_https_server esp_http_server esp_http_client esp_wifi esp_netif nvs_flash json
           mbedtls bt lwip esp_timer esp_app_format app_update esp-tls espressif__mdns
)
