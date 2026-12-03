package com.mirzadev.hihumodz

import android.app.Application
import android.media.MediaPlayer
import android.util.Log

class HihuApplication : Application() {

    override fun onCreate() {
        super.onCreate()

        val player = MediaPlayer.create(this, R.raw.hihu)
        if (player == null) {
            Log.e(TAG, "Unable to load startup audio resource")
            return
        }

        player.setOnCompletionListener { it.release() }
        player.start()
    }

    private companion object {
        const val TAG = "HihuApplication"
    }
}
