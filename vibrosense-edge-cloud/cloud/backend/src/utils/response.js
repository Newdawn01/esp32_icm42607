/**
 * 统一响应格式工具
 * 前端 request.js 拦截器期望 { code, message, data } 格式
 * code=0 表示成功，非 0 表示失败
 */

function ok(res, data = null, message = 'success') {
  return res.json({ code: 0, message, data })
}

function fail(res, message = 'error', code = -1, status = 400) {
  return res.status(status).json({ code, message, data: null })
}

function notFound(res, message = 'Not found') {
  return fail(res, message, 404, 404)
}

function unauthorized(res, message = 'Unauthorized') {
  return fail(res, message, 401, 401)
}

function serverError(res, message = 'Internal server error') {
  return fail(res, message, 500, 500)
}

module.exports = { ok, fail, notFound, unauthorized, serverError }
