Config = {}

--- Minutes between on-duty paychecks (bank deposit).
Config.PayIntervalMinutes = 15

--- Job id → label and grade index → { label, salary }.
Config.Jobs = {
    unemployed = {
        label = 'Unemployed',
        grades = {
            [0] = { label = 'Freelancer', salary = 0 },
        },
    },
    police = {
        label = 'Police',
        grades = {
            [0] = { label = 'Cadet', salary = 450 },
            [1] = { label = 'Officer', salary = 650 },
            [2] = { label = 'Sergeant', salary = 850 },
            [3] = { label = 'Lieutenant', salary = 1050 },
        },
    },
    mechanic = {
        label = 'Mechanic',
        grades = {
            [0] = { label = 'Trainee', salary = 300 },
            [1] = { label = 'Technician', salary = 500 },
            [2] = { label = 'Master', salary = 700 },
        },
    },
    delivery = {
        label = 'Delivery',
        grades = {
            [0] = { label = 'Courier', salary = 325 },
            [1] = { label = 'Trucker', salary = 500 },
        },
    },
    tow = {
        label = 'Towing',
        grades = {
            [0] = { label = 'Operator', salary = 350 },
            [1] = { label = 'Supervisor', salary = 525 },
        },
    },
    ems = {
        label = 'EMS',
        grades = {
            [0] = { label = 'EMT', salary = 450 },
            [1] = { label = 'Paramedic', salary = 625 },
        },
    },
    taxi = {
        label = 'Taxi',
        grades = {
            [0] = { label = 'Driver', salary = 350 },
            [1] = { label = 'Senior Driver', salary = 500 },
        },
    },
}