package dev.reixaforge.cardsnx

import org.junit.Assert.assertEquals
import org.junit.Test

class SmokeTest {
    @Test
    fun appIdIsCardsNx() {
        assertEquals("dev.reixaforge.cardsnx", BuildConfig.APPLICATION_ID)
    }
}
