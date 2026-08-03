# Stage 1: 构建前端
FROM node:18-alpine AS frontend
WORKDIR /frontend
COPY cloud/frontend/package*.json ./
RUN npm install
COPY cloud/frontend/ .
RUN npm run build

# Stage 2: 后端
FROM node:18-alpine

WORKDIR /app

COPY cloud/backend/package*.json ./
RUN npm install --production

COPY cloud/backend/ .

# 拷贝前端 dist
COPY --from=frontend /frontend/dist ./frontend-dist

RUN mkdir -p uploads

EXPOSE 3000

CMD ["node", "src/index.js"]
