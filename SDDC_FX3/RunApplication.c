/*
 * RunApplication.c
 *
 *  Created on: 21/set/2020
 *
 *  HF103_FX3 project
 *  Author: Oscar Steila
 *  modified from: SuperSpeed Device Design By Example - John Hyde
 *
 *  https://sdr-prototypes.blogspot.com/
 */
#include "Application.h"

#include "Si5351.h"

#include "health.h"

#include "gpif_states.h"

#define R828D_I2C_ADDR		0x74

#include "radio.h"

// Declare external functions
extern void CheckStatus(char* StringPtr, CyU3PReturnStatus_t Status);
extern void CheckStatusSilent(char* StringPtr, CyU3PReturnStatus_t Status);
extern CyU3PReturnStatus_t InitializeDebugConsole(void);
extern void IndicateError(uint16_t ErrorCode);
extern CyU3PReturnStatus_t InitializeUSB(uint8_t hwconfig);
extern void ParseCommand(void);

// Declare external data
extern const char* EventName[];
extern uint32_t glDMACount;

// Global data owned by this module
CyBool_t glIsApplnActive = CyFalse;     // Set true once device is enumerated
CyU3PQueue glEventAvailable;			  	// Used for thread communications
uint32_t glEventAvailableQueue[16] __attribute__ ((aligned (32)));// Queue for up to 16 uint32_t pointers
uint32_t glQevent __attribute__ ((aligned (32)));
CyU3PThread glThreadHandle[APP_THREADS];		// Handles to my Application Threads
void *glStackPtr[APP_THREADS];				// Stack allocated to each thread

uint8_t glHWconfig = NORADIO;       // Hardware config type BBRF103
/* Board ops dispatch (radio/radio.h). Starts on the safe no-op set so
 * it is never NULL; selected alongside glHWconfig at boot. */
const struct RadioOps *glRadioOps = &noradio_ops;
uint16_t glFWconfig = (FIRMWARE_VER_MAJOR << 8) | FIRMWARE_VER_MINOR;    // Firmware rc1 ver 1.02

CyU3PReturnStatus_t
ConfGPIOSimple(uint8_t gpioid, uint8_t mode)
{
	CyU3PReturnStatus_t status;
	CyU3PGpioSimpleConfig_t gpioConfig;

	status = CyU3PDeviceGpioOverride(gpioid, CyTrue);
	CheckStatusSilent("CyU3PDeviceGpioOverride", status);

	gpioConfig.outValue    = CyFalse;
	gpioConfig.inputEn     = (mode != GPIO_OUTPUT) ? CyTrue : CyFalse;
	gpioConfig.driveLowEn  = (mode == GPIO_OUTPUT) ? CyTrue : CyFalse;
	gpioConfig.driveHighEn = (mode == GPIO_OUTPUT) ? CyTrue : CyFalse;
	gpioConfig.intrMode    = CY_U3P_GPIO_NO_INTR;

	status = CyU3PGpioSetSimpleConfig(gpioid, &gpioConfig);
	CheckStatusSilent("CyU3PGpioSetSimpleConfig", status);

	if (mode == GPIO_INPUT)
		CyU3PGpioSetIoMode(gpioid, CY_U3P_GPIO_IO_MODE_NONE);
	else if (mode == GPIO_INPUT_PU)
		CyU3PGpioSetIoMode(gpioid, CY_U3P_GPIO_IO_MODE_WPU);

	return status;
}

/* Legacy wrappers -- kept for existing call sites */
CyU3PReturnStatus_t ConfGPIOsimpleout(uint8_t gpioid)   { return ConfGPIOSimple(gpioid, GPIO_OUTPUT); }
CyU3PReturnStatus_t ConfGPIOsimpleinput(uint8_t gpioid)  { return ConfGPIOSimple(gpioid, GPIO_INPUT); }
CyU3PReturnStatus_t ConfGPIOsimpleinputPU(uint8_t gpioid) { return ConfGPIOSimple(gpioid, GPIO_INPUT_PU); }

void
GpioInitClock()
{
	CyU3PReturnStatus_t Status;
    CyU3PGpioClock_t gpioClock;

    /* Init the GPIO module */
    gpioClock.fastClkDiv = 2;
    gpioClock.slowClkDiv = 0;
    gpioClock.simpleDiv = CY_U3P_GPIO_SIMPLE_DIV_BY_2;
    gpioClock.clkSrc = CY_U3P_SYS_CLK;
    gpioClock.halfDiv = 0;
    Status = CyU3PGpioInit(&gpioClock,   NULL);
    CheckStatus("CyU3PGpioInit", Status);
}



void MsgParsing(uint32_t qevent)
{
	uint8_t label;
	label = qevent >> 24; //  label4bit|data24bit
	switch (label)
	{
		case 0:
			DebugPrint(4, "\r\nEvent received = %s   \r\n", EventName[(uint8_t)qevent]);
			break;
		case 1:
			DebugPrint(4, "\r\nVendor request = %x  %x  %x\r\n", (uint8_t)( qevent >> 16), (uint8_t) (qevent >> 8) , (uint8_t) qevent );
			break;
		case 2:
			DebugPrint(4, "\r\nPIB error 0x%x\r\n", (uint16_t) qevent);
			break;
		case USER_COMMAND_AVAILABLE:
			ParseCommand();
			break;
	}
}

/* Periodic health work — must run from every main-loop iteration in
 * BOTH wait-for-enumeration and run-forever loops, so EP0 hangs
 * during USB enumeration are caught too.  Bumps the main-thread
 * heartbeat (gating the HWDT pet so Level 5 catches main-thread
 * death) and runs the Level-4 EP0 evaluator. */
static void health_tick(void)
{
	health_main_heartbeat();
	{
		health_status_t hs = health_evaluate();
		if (hs != HEALTH_OK)
		{
			DebugPrint(4, "\r\nHEALTH: status=%d, recovering", hs);
			health_recover(hs);
		}
	}
}

/* Check for the HANGMAIN test trigger.  If set, enter an infinite
 * spin to simulate main-thread death — heartbeat freezes, WD timer
 * stops petting, HWDT fires within HWDT_PERIOD_MS.  Called at the
 * top of each main-loop iteration. */
static void health_check_hang_request(void)
{
	if (glHealthHangMain)
	{
		DebugPrint(4, "\r\nHANGMAIN: spinning forever — HWDT should reset us");
		while (1) { /* spin until HWDT */ }
	}
}

void ApplicationThread ( uint32_t input)
{
	// input is passed to this routine from CyU3PThreadCreate, useful if the same code is used for multiple threads
#ifndef _DEBUG_USB_
	int32_t Seconds = 0;  // second count in serial debug
#endif
	uint32_t nline;
    CyU3PReturnStatus_t Status;

    /* RX888mk2-only firmware: the hardware model is fixed.  The previous
     * boot-time autodetect probed the R828D tuner over I2C and fell back to
     * NORADIO on any failure, so a disturbed or corrupted I2C bus could
     * silently brick the device into a non-streaming state that a firmware
     * reload could not clear (only a power cycle could).  Hardcode the model
     * and bring up the clock unconditionally: a failed Si5351 init no longer
     * blocks enumeration, and a later STARTADC re-establishes the sample
     * clock.  See issue #158. */
    glHWconfig = RX888r2;
    glRadioOps = &rx888r2_ops;

    GpioInitClock();

    Status = I2cInit ();
    if (Status != CY_U3P_SUCCESS)
        DebugPrint(4, "I2cInit failed to initialize. Error code: %d.", Status);
    else
    {
        Status = Si5351Init();
        if (Status != CY_U3P_SUCCESS)
            DebugPrint(4, "Si5351Init failed to initialize. Error code: %d.", Status);
    }
    DebugPrint(4, "HWconfig: %d.", glHWconfig);

    glRadioOps->GpioInitialize();

    // Spin up the USB Connection
	Status = InitializeUSB(glHWconfig);
	CheckStatus("Initialize USB", Status);
	if (Status == CY_U3P_SUCCESS)
	    {
	    	DebugPrint(4, "\r\nApplication started with %d", input);
			// Wait for the device to be enumerated
	    	while (!glIsApplnActive)
			{
				// Check for USB CallBack Events every 100msec
	    		CyU3PThreadSleep(100);
				health_check_hang_request();  /* HANGMAIN test trigger */
				health_tick();  /* Level 4 + 5 watchdog, must run pre-enum too */
				while( CyU3PQueueReceive(&glEventAvailable, &glQevent, CYU3P_NO_WAIT)== 0)
					{
						MsgParsing(glQevent);
					}
			}

	    	// Now run forever
			DebugPrint(4, "\r\nMAIN now running forever: ");
			while(1)
			{
				// Check for User Commands (and other CallBack Events) every 100msec
				CyU3PThreadSleep(100);
				health_check_hang_request();  /* HANGMAIN test trigger */
				health_tick();  /* Level 4 + 5 watchdog */
				nline =0;
				while( CyU3PQueueReceive(&glEventAvailable, &glQevent, CYU3P_NO_WAIT)== 0)
				{
					if (nline++ == 0) DebugPrint(4, "\r\n"); //first line
					MsgParsing(glQevent);
				}
				/* Streaming watchdog (Level 1) now runs via health_tick()
				 * above: health_evaluate() detects the DMA stall and
				 * health_recover(HEALTH_WEDGED_STREAMING) rebuilds the
				 * pipeline.  Migrated out of this loop in issue #115. */

#ifndef _DEBUG_USB_  // second count in serial debug
				if (glDMACount > 7812)
				{
					glDMACount -= 7812;
					DebugPrint(4, "%d, \n", Seconds++);
				}
#endif
			}			
	    }
	 DebugPrint(4, "\r\nApplication failed to initialize. Error code: %d.\r\n", Status);
	 	 // Returning here will stop the Application Thread running - it failed anyway so this is OK
}

/* Application define function which creates the threads. */
void CyFxApplicationDefine (void) {

    uint32_t Status;

    // If I get here then RTOS has started correctly, turn off ErrorIndicator
	IndicateError(0);

    // Create any needed resources then the Application thread
    Status = InitializeDebugConsole();
    CheckStatus("Initialize Debug Console", Status);

    // Initialize the recovery state machine (no-op for events not yet wired).
    health_init();

    // Create Queue used to transfer callback messages
        Status = CyU3PQueueCreate(&glEventAvailable, 1, &glEventAvailableQueue, sizeof(glEventAvailableQueue));
        CheckStatus("Create EventAvailableQueue", Status);


    glStackPtr[0] = CyU3PMemAlloc (FIFO_THREAD_STACK);
    Status = CyU3PThreadCreate (&glThreadHandle[0],                  /* Slave FIFO app thread structure */
                          "11:HF103_ADC2USB30",                     /* Thread ID and thread name */
                          ApplicationThread,                   /* Slave FIFO app thread entry function */
                          0,                                       /* No input parameter to thread */
                          glStackPtr[0],                                     /* Pointer to the allocated thread stack */
                          FIFO_THREAD_STACK,               /* App Thread stack size */
                          FIFO_THREAD_PRIORITY,            /* App Thread priority */
                          FIFO_THREAD_PRIORITY,            /* App Thread pre-emption threshold */
                          CYU3P_NO_TIME_SLICE,                     /* No time slice for the application thread */
                          CYU3P_AUTO_START                         /* Start the thread immediately */
                          );

    /* Check the return code*/
    CheckStatus("CyFxApplicationDefine",Status);
    if (Status != 0)
    	while(1); // Application cannot continue. Loop indefinitely
}

