package dev.reixaforge.cardsnx

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent { Placeholder() }
    }
}

@Composable
private fun Placeholder() {
    val night = Color(0xFF070B1D)
    MaterialTheme(colorScheme = darkColorScheme(background = night, primary = Color(0xFF5CC8FF))) {
        Box(
            modifier = Modifier.fillMaxSize().background(night),
            contentAlignment = Alignment.Center,
        ) {
            Text(text = "CardsNX", color = Color.White, style = MaterialTheme.typography.headlineMedium)
        }
    }
}
