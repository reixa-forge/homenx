package dev.reixaforge.cardsnx

import org.junit.Assert.assertEquals
import org.junit.Test

class SmokeTest {
    @Test
    fun appIdIsCardsNx() {
        assertEquals("dev.reixaforge.WRONG", BuildConfig.APPLICATION_ID)
    }
}
