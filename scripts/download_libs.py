import urllib.request
import os

url = "https://cdn.jsdelivr.net/npm/uplot@1.6.24/dist/uPlot.iife.min.js"
dir_path = "data/www"
file_path = os.path.join(dir_path, "uPlot.iife.min.js")

if not os.path.exists(dir_path):
    os.makedirs(dir_path)

try:
    print(f"正在下载 {url} ...")
    urllib.request.urlretrieve(url, file_path)
    print(f"已下载到 {file_path}")
except Exception as e:
    print(f"下载失败: {e}")
