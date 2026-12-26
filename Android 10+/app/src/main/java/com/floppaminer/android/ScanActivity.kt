package com.floppaminer.android

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.ImageFormat
import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CameraMetadata
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.hardware.display.DisplayManager
import android.media.ImageReader
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.util.Size
import android.view.Surface
import android.view.TextureView
import android.widget.TextView
import java.util.concurrent.Executor
import kotlin.math.abs
import kotlin.math.max

class ScanActivity : Activity() {
    private lateinit var preview: TextureView
    private lateinit var status: TextView
    private val thread = HandlerThread("floppa-qr")
    private lateinit var handler: Handler
    @Volatile private var paused = true
    private var opening = false
    private var camera: CameraDevice? = null
    private var session: CameraCaptureSession? = null
    private var reader: ImageReader? = null
    private var sensorOrientation = 0
    private var previewSize = Size(1280, 720)
    private val decoder = QrFrameDecoder()
    @Volatile private var done = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_scan)
        preview = findViewById(R.id.scanPreview)
        status = findViewById(R.id.scanStatus)
        findViewById<TextView>(R.id.scanCancel).setOnClickListener { finish() }
        thread.start()
        handler = Handler(thread.looper)
        preview.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
            override fun onSurfaceTextureAvailable(surface: SurfaceTexture, width: Int, height: Int) {
                handler.post { openCamera() }
            }
            override fun onSurfaceTextureSizeChanged(surface: SurfaceTexture, width: Int, height: Int) = updateTransform()
            override fun onSurfaceTextureDestroyed(surface: SurfaceTexture) = true
            override fun onSurfaceTextureUpdated(surface: SurfaceTexture) {}
        }
    }

    override fun onResume() {
        super.onResume()
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            finish()
            return
        }
        paused = false
        getSystemService(DisplayManager::class.java)?.registerDisplayListener(displayListener, null)
        if (preview.isAvailable) handler.post { openCamera() }
    }

    override fun onPause() {
        paused = true
        getSystemService(DisplayManager::class.java)?.unregisterDisplayListener(displayListener)
        handler.post { closeCamera() }
        super.onPause()
    }

    override fun onDestroy() {
        handler.post { closeCamera() }
        thread.quitSafely()
        super.onDestroy()
    }

    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) {}
        override fun onDisplayRemoved(displayId: Int) {}
        override fun onDisplayChanged(displayId: Int) = updateTransform()
    }

    private fun openCamera() {
        if (paused || opening || camera != null) return
        val manager = getSystemService(CameraManager::class.java) ?: return fail("Camera unavailable")
        try {
            val id = manager.cameraIdList.firstOrNull {
                manager.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == CameraMetadata.LENS_FACING_BACK
            } ?: manager.cameraIdList.firstOrNull() ?: return fail("No camera available")
            val chars = manager.getCameraCharacteristics(id)
            sensorOrientation = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 0
            val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP) ?: return fail("Camera unavailable")
            val yuv = pick(map.getOutputSizes(ImageFormat.YUV_420_888), 1280 * 720, null) ?: return fail("Camera unavailable")
            previewSize = pick(map.getOutputSizes(SurfaceTexture::class.java), 1920 * 1080, yuv) ?: yuv
            reader = ImageReader.newInstance(yuv.width, yuv.height, ImageFormat.YUV_420_888, 2).also {
                it.setOnImageAvailableListener({ r -> decode(r) }, handler)
            }
            opening = true
            manager.openCamera(id, object : CameraDevice.StateCallback() {
                override fun onOpened(device: CameraDevice) {
                    opening = false
                    if (paused || reader == null) {
                        device.close()
                        if (!paused) handler.post { openCamera() }
                        return
                    }
                    camera = device
                    startPreview(device)
                }
                override fun onDisconnected(device: CameraDevice) {
                    opening = false
                    device.close()
                    camera = null
                }
                override fun onError(device: CameraDevice, error: Int) {
                    opening = false
                    device.close()
                    camera = null
                    fail("Camera unavailable (error $error)")
                }
            }, handler)
        } catch (e: SecurityException) {
            opening = false
            fail("Camera access denied")
        } catch (e: Exception) {
            opening = false
            fail("Camera unavailable")
        }
    }

    private fun pick(sizes: Array<Size>?, maxArea: Int, aspectOf: Size?): Size? {
        val candidates = sizes.orEmpty().filter { it.width * it.height <= maxArea && it.width >= 480 }
        val sameAspect = if (aspectOf == null) candidates
        else candidates.filter { abs(it.width * aspectOf.height - it.height * aspectOf.width) <= it.height * aspectOf.height / 50 }
        return (sameAspect.ifEmpty { candidates }).maxByOrNull { it.width * it.height }
    }

    private fun startPreview(device: CameraDevice) {
        val h = handler
        val texture = preview.surfaceTexture ?: return
        val imageReader = reader ?: return
        texture.setDefaultBufferSize(previewSize.width, previewSize.height)
        val previewSurface = Surface(texture)
        runOnUiThread { updateTransform() }
        val executor = Executor { h.post(it) }
        val outputs = listOf(OutputConfiguration(previewSurface), OutputConfiguration(imageReader.surface))
        try {
            device.createCaptureSession(SessionConfiguration(SessionConfiguration.SESSION_REGULAR, outputs, executor,
                object : CameraCaptureSession.StateCallback() {
                    override fun onConfigured(s: CameraCaptureSession) {
                        session = s
                        val request = device.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                            addTarget(previewSurface)
                            addTarget(imageReader.surface)
                            set(CaptureRequest.CONTROL_MODE, CameraMetadata.CONTROL_MODE_AUTO)
                            set(CaptureRequest.CONTROL_AF_MODE, CameraMetadata.CONTROL_AF_MODE_CONTINUOUS_PICTURE)
                        }
                        try {
                            s.setRepeatingRequest(request.build(), null, h)
                        } catch (e: Exception) {
                            fail("Camera unavailable")
                        }
                    }
                    override fun onConfigureFailed(s: CameraCaptureSession) = fail("Camera unavailable")
                }))
        } catch (e: Exception) {
            fail("Camera unavailable")
        }
    }

    private fun updateTransform() {
        val viewW = preview.width.toFloat()
        val viewH = preview.height.toFloat()
        if (viewW <= 0f || viewH <= 0f) return
        val rotation = displayRotation()
        val sideways = sensorOrientation % 180 != 0
        val contentW = (if (sideways) previewSize.height else previewSize.width).toFloat()
        val contentH = (if (sideways) previewSize.width else previewSize.height).toFloat()
        val m = Matrix()
        m.setScale(contentW / viewW, contentH / viewH)
        m.postTranslate(-contentW / 2f, -contentH / 2f)
        m.postRotate(-90f * rotation)
        val rotatedW = if (rotation % 2 == 1) contentH else contentW
        val rotatedH = if (rotation % 2 == 1) contentW else contentH
        val scale = max(viewW / rotatedW, viewH / rotatedH)
        m.postScale(scale, scale)
        m.postTranslate(viewW / 2f, viewH / 2f)
        preview.setTransform(m)
    }

    private fun decode(r: ImageReader) {
        val image = try { r.acquireLatestImage() } catch (e: IllegalStateException) { null } ?: return
        val text = try {
            if (done) return
            val plane = image.planes[0]
            val luma = QrFrameDecoder.packLuma(plane.buffer, image.width, image.height, plane.rowStride)
            decoder.decode(luma, image.width, image.height)
        } finally {
            image.close()
        }
        if (text.isNullOrEmpty() || done) return
        done = true
        runOnUiThread {
            setResult(RESULT_OK, Intent().putExtra(EXTRA_TEXT, text))
            finish()
        }
    }

    @Suppress("DEPRECATION")
    private fun displayRotation(): Int =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) display?.rotation ?: Surface.ROTATION_0
        else windowManager.defaultDisplay.rotation

    private fun fail(message: String) {
        runOnUiThread { status.text = "$message. Type the address instead." }
    }

    private fun closeCamera() {
        try { session?.close() } catch (e: Exception) {}
        session = null
        try { camera?.close() } catch (e: Exception) {}
        camera = null
        try { reader?.close() } catch (e: Exception) {}
        reader = null
    }

    companion object {
        const val EXTRA_TEXT = "qr_text"
    }
}
