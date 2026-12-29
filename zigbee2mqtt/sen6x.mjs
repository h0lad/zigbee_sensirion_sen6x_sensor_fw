import {Zcl} from 'zigbee-herdsman';
import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';
import * as reporting from 'zigbee-herdsman-converters/lib/reporting';

const e = exposes.presets;
const access = exposes.access;

const sensorStates =
    [ 'absent', 'starting', 'ready', 'unsupported', 'error', 'cleaning' ];
const reportingStates = [ 'CYCLIC', 'ADAPTIVE_LEARNING', 'ADAPTIVE' ];
const announcedModels = new WeakMap();
const particleStates = [
  'unavailable', 'partial', 'complete', 'fan_warning', 'fault_latched',
  'status_unknown'
];

function writable(name, ID, type) {
  return {name, ID, type, write : true};
}

const sensorCluster = {
  name : 'sen6xSensor',
  ID : 0xfc00,
  attributes : {
    sensorModel : {name : 'sensorModel', ID : 0, type : Zcl.DataType.ENUM8},
    sensorState : {name : 'sensorState', ID : 1, type : Zcl.DataType.ENUM8},
    deviceStatus :
        {name : 'deviceStatus', ID : 2, type : Zcl.DataType.BITMAP32},
    manualClean : writable('manualClean', 3, Zcl.DataType.BOOLEAN),
    cleanInterval : writable('cleanInterval', 4, Zcl.DataType.UINT8),
    sensorIdentity :
        {name : 'sensorIdentity', ID : 5, type : Zcl.DataType.OCTET_STR},
    particleStatus :
        {name : 'particleStatus', ID : 6, type : Zcl.DataType.ENUM8},
    reportInterval : writable('reportInterval', 7, Zcl.DataType.UINT16),
    adaptiveReporting : writable('adaptiveReporting', 8, Zcl.DataType.BOOLEAN),
    reportMaxInterval : writable('reportMaxInterval', 9, Zcl.DataType.UINT16),
    reportLearningPeriod :
        {name : 'reportLearningPeriod', ID : 10, type : Zcl.DataType.UINT16},
    reportingStatus :
        {name : 'reportingStatus', ID : 11, type : Zcl.DataType.ENUM8},
  },
  commands : {},
  commandsResponse : {},
};

const measurements =
    [
      {
        cluster : 'msTemperatureMeasurement',
        property : 'temperature',
        scale : 0.01,
        invalid : -32768,
        change : 30
      },
      {
        cluster : 'msRelativeHumidity',
        property : 'humidity',
        scale : 0.01,
        invalid : 65535,
        change : 200
      },
      {
        cluster : 'msCO2',
        property : 'co2',
        scale : 1000000,
        change : 0.00005,
        requires : 'co2'
      },
      {
        endpoint : 5,
        property : 'voc_index',
        label : 'VOC index',
        description : 'Sensirion VOC index',
        requires : 'gas'
      },
      {
        endpoint : 6,
        property : 'nox_index',
        label : 'NOx index',
        description : 'Sensirion NOx index',
        requires : 'gas'
      },
      {
        endpoint : 7,
        property : 'formaldehyde',
        unit : 'ppb',
        requires : 'formaldehyde'
      },
      {
        endpoint : 8,
        property : 'particles_03_05',
        unit : 'particles/cm³',
        decimals : 1,
        label : 'Particles 0.3–0.5 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 9,
        property : 'particles_05_1',
        unit : 'particles/cm³',
        decimals : 1,
        label : 'Particles 0.5–1 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 10,
        property : 'particles_1_25',
        unit : 'particles/cm³',
        decimals : 1,
        label : 'Particles 1–2.5 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 11,
        property : 'particles_25_4',
        unit : 'particles/cm³',
        decimals : 1,
        label : 'Particles 2.5–4 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 12,
        property : 'particles_4_10',
        unit : 'particles/cm³',
        decimals : 1,
        label : 'Particles 4–10 µm',
        change : 0.1,
        requires : 'universal'
      },
    ].map((field) => field.cluster
                         ? {endpoint : 1, attribute : 'measuredValue', ...field}
                         : {
                             cluster : 'genAnalogInput',
                             attribute : 'presentValue',
                             change : 1,
                             ...field
                           });

const variants = [
  {name : 'SEN62', gas : false, co2 : false, formaldehyde : false},
  {name : 'SEN63C', gas : false, co2 : true, formaldehyde : false},
  {name : 'SEN65', gas : true, co2 : false, formaldehyde : false},
  {name : 'SEN66', gas : true, co2 : true, formaldehyde : false},
  {name : 'SEN68', gas : true, co2 : false, formaldehyde : true},
  {name : 'SEN69C', gas : true, co2 : true, formaldehyde : true},
];

function sensorEndpoint(device) {
  // Converter hot reload does not run the extension's start hook. Refresh the
  // custom schema before reads/writes so newly added attributes are known.
  device.addCustomCluster?.('sen6xSensor', sensorCluster);
  return device.getEndpoint(1);
}

function detectedVariant(device) {
  const model = device?.getEndpoint?.(1)?.getClusterAttributeValue?.(
      'sen6xSensor', 'sensorModel');
  return variants[model];
}

function available(field, detected) {
  return !detected || !field.requires || field.requires === 'universal' ||
         Boolean(detected[field.requires]);
}

function cacheModel(endpoint, sensorModel) {
  if (variants[sensorModel]) {
    endpoint?.saveClusterAttributeKeyValue?.('sen6xSensor', {sensorModel});
  }
}

function normalize(value, scale = 1, invalid, decimals = 2) {
  if (!Number.isFinite(value) || value === invalid) {
    return null;
  }

  const factor = 10 ** decimals;
  return Math.round(value * scale * factor) / factor;
}

const fanSpeedWarningMask = 1 << 21;
const latchedSensorErrors = [
  [ 12, 'co2_1' ],
  [ 11, 'pm' ],
  [ 10, 'formaldehyde' ],
  [ 9, 'co2_2' ],
  [ 7, 'gas' ],
  [ 6, 'temperature_humidity' ],
  [ 4, 'fan' ],
];

function validInterval(value) {
  return Number.isInteger(value) && value >= 5 && value <= 3600;
}

const adaptiveSettings = [
  {
    key : 'adaptive_reporting',
    attribute : 'adaptiveReporting',
    description : 'Learn background noise with cyclic reports, then report relative changes and a periodic heartbeat'
  },
  {
    key : 'report_max_interval',
    attribute : 'reportMaxInterval',
    min : 300,
    max : 3600,
    unit : 's',
    description : 'Periodic interval after learning (default 1800 s). Events report sooner; each report restarts the timer.'
  },
  {
    key : 'report_learning_period',
    attribute : 'reportLearningPeriod',
    min : 5,
    max : 1440,
    readonly : true,
    unit : 'min',
    description : 'Learning duration reported by the device; updated firmware uses 1440 minutes (24 hours)'
  },
];

async function readReporting(endpoint) {
  try {
    const settings = await endpoint.read(
        'sen6xSensor', adaptiveSettings.map(setting => setting.attribute));
    return settings?.adaptiveReporting === undefined ? undefined : settings;
  } catch (error) {
    if (error.code !== Zcl.Status.UNSUPPORTED_ATTRIBUTE) {
      throw error;
    }
  }
}

function decodeStatus({
  sensorModel,
  sensorState,
  deviceStatus,
  cleanInterval,
  sensorIdentity,
  particleStatus,
  reportInterval,
  reportingStatus,
  ...settings
}) {
  const result = {};
  if (reportingStatus !== undefined) {
    result.reporting_status = reportingStates[reportingStatus] ?? null;
  }
  if (reportInterval !== undefined) {
    result.report_interval =
        validInterval(reportInterval) ? reportInterval : null;
  }

  for (const {key, attribute, min, max, unit} of adaptiveSettings) {
    const value = settings[attribute];
    if (value !== undefined) {
      result[key] =
          unit
              ? (Number.isInteger(value) && value >= min && value <= max ? value
                                                                         : null)
              : ([ 0, 1, false, true ].includes(value) ? Boolean(value) : null);
    }
  }

  if (cleanInterval !== undefined) {
    result.auto_clean_interval = normalize(cleanInterval, 1, 255);
  }

  if (deviceStatus !== undefined) {
    const valid = Number.isInteger(deviceStatus) && deviceStatus >= 0 &&
                  deviceStatus < 0xffffffff;
    const errors =
        latchedSensorErrors.filter(([ bit ]) => deviceStatus & (1 << bit))
            .map(([, name ]) => name);
    result.fan_speed_warning =
        valid ? Boolean(deviceStatus & fanSpeedWarningMask) : null;
    result.sensor_errors = valid ? (errors.join(', ') || 'none') : null;
  }

  const detected = variants[sensorModel];
  if (sensorModel !== undefined) {
    result.sensor_model = detected?.name ?? null;
  }

  if (sensorState !== undefined) {
    result.sensor_status = sensorStates[sensorState] ?? 'error';
    if ([ 'absent', 'unsupported' ].includes(result.sensor_status)) {
      result.sensor_model = null;
    }
  }

  if (sensorIdentity !== undefined ||
      [ 'absent', 'unsupported' ].includes(result.sensor_status)) {
    const data =
        sensorIdentity instanceof Uint8Array || Array.isArray(sensorIdentity)
            ? Buffer.from(sensorIdentity)
            : null;
    const valid = data?.length === 34 &&
                  !['absent', 'unsupported'].includes(result.sensor_status);
    const end = valid ? data.indexOf(0, 2) : -1;
    const serial = end > 2 ? data.toString('latin1', 2, end) : '';
    result.sensor_serial = /^[\x20-\x7e]+$/.test(serial) ? serial : null;
    result.sensor_firmware = valid && data.readUInt16BE() !== 0xffff
                                 ? `${data[0]}.${data[1]}`
                                 : null;
  }

  const unavailable =
      sensorState !== undefined && result.sensor_status !== 'ready';
  if (unavailable || particleStatus !== undefined) {
    result.particle_status =
        unavailable ? 'unavailable' : (particleStates[particleStatus] ?? null);
  }

  if (deviceStatus === undefined &&
      [ 'absent', 'unsupported', 'starting', 'cleaning' ].includes(
          result.sensor_status)) {
    result.fan_speed_warning = null;
    result.sensor_errors = null;
  }

  for (const field of measurements) {
    if (unavailable ||
        (sensorModel !== undefined && field.requires &&
         field.requires !== 'universal' && !detected?.[field.requires])) {
      result[field.property] = null;
    }
  }

  return result;
}

function measurementExpose({cluster, property, label, unit, description}) {
  const expose = cluster === 'genAnalogInput'
                     ? e.numeric(property, access.STATE_GET)
                     : e[property]().withAccess(access.STATE_GET);
  if (label) expose.withLabel(label);
  if (description) expose.withDescription(description);
  return unit ? expose.withUnit(unit) : expose;
}

function createDefinition(variant) {
  const fields = measurements.filter((field) => !field.requires ||
                                                variant[field.requires]);
  const properties = new Map(fields.map((field) => [field.property, field]));
  const sensors = fields.map(measurementExpose);
  const controls = [];

  function configureMeasurement(target, field, seconds, managed) {
    return target.configureReporting(
        field.cluster, [ {
          attribute : field.attribute,
          minimumReportInterval : managed ? 0 : seconds,
          maximumReportInterval : managed ? 0xffff : Math.max(300, seconds * 2),
          reportableChange : field.change,
        } ]);
  }

  const clusters = new Set(fields.map((field) => field.cluster));
  const fromZigbee = [...clusters ].map(
      (cluster) => ({
        cluster,
        type : [ 'attributeReport', 'readResponse' ],
        convert : (model, message) => {
          const field =
              fields.find((item) => item.cluster === cluster &&
                                    item.endpoint === message.endpoint.ID);
          if (field && message.data[field.attribute] !== undefined) {
            return {
              [field.property] : normalize(message.data[field.attribute],
                                           field.scale, field.invalid,
                                           field.decimals)
            };
          }
        },
      }));

  if (variant.universal) {
    fromZigbee.push({
      cluster : 'sen6xSensor',
      type : [ 'attributeReport', 'readResponse' ],
      convert : (model, message, publish, options, meta) => {
        const sensorModel = message.data.sensorModel;
        const device = meta?.device;
        cacheModel(device?.getEndpoint?.(1) ?? message.endpoint, sensorModel);
        // Herdsman may already have cached the new model before conversion.
        if (device && variants[sensorModel] &&
            announcedModels.get(device) !== sensorModel) {
          announcedModels.set(device, sensorModel);
          meta.deviceExposesChanged?.();
        }
        return decodeStatus(message.data);
      },
    });

    sensors.push(
        e.numeric('report_interval', access.ALL)
            .withCategory('config')
            .withUnit('s')
            .withValueMin(5)
            .withValueMax(3600)
            .withValueStep(1)
            .withDescription(
                'Cyclic reporting interval, also used while learning.'));
    controls.push({
      key : [ 'report_interval' ],
      convertGet : async (entity, key, meta) => {
        await sensorEndpoint(meta.device).read('sen6xSensor',
                                              [ 'reportInterval' ]);
      },
      convertSet : async (entity, key, value, meta) => {
        if (!validInterval(value)) {
          throw new Error('Report interval must be 5–3600 whole seconds');
        }

        const endpoint = sensorEndpoint(meta.device);
        const managed = await readReporting(endpoint);
        await endpoint.write('sen6xSensor', {reportInterval : value});
        const actual = await endpoint.read('sen6xSensor', [ 'reportInterval' ]);
        if (actual.reportInterval !== value) {
          throw new Error('Device did not confirm the requested interval');
        }

        if (managed) {
          return;
        }

        for (const field of fields) {
          const target = meta.device.getEndpoint(field.endpoint);
          if (target) {
            await configureMeasurement(target, field, value);
          }
        }
      },
    });

    for (const {key, attribute, min, max, unit, description, readonly} of
             adaptiveSettings) {
      const control = unit ? e.numeric(key, readonly ? access.STATE_GET
                                                     : access.ALL)
                                 .withUnit(unit)
                                 .withValueMin(min)
                                 .withValueMax(max)
                                 .withValueStep(1)
                           : e.binary(key, access.ALL, true, false);
      sensors.push(control.withCategory(readonly ? 'diagnostic' : 'config')
                       .withDescription(description));
      const converter = {
        key : [ key ],
        convertGet : async (entity, key, meta) => {
          await sensorEndpoint(meta.device).read('sen6xSensor', [ attribute ]);
        },
      };
      if (!readonly) {
        converter.convertSet = async (entity, key, value, meta) => {
          const endpoint = sensorEndpoint(meta.device);
          if (unit ? !Number.isInteger(value) || value < min || value > max
                   : typeof value !== 'boolean') {
            throw new Error('Invalid ' + key);
          }
          await endpoint.write('sen6xSensor', {[attribute] : Number(value)});
          const actual = await endpoint.read('sen6xSensor', [ attribute ]);
          if (decodeStatus(actual)[key] !== value) {
            throw new Error('Device did not confirm ' + key);
          }
          return {state : {[key] : value}};
        };
      }
      controls.push(converter);
    }

    sensors.push(
        e.numeric('auto_clean_interval', access.ALL)
            .withCategory('config')
            .withUnit('d')
            .withValueMin(0)
            .withValueMax(254)
            .withValueStep(1)
            .withDescription(
                'Days of continuous measurement between fan cleaning cycles. Zero disables cleaning.'));
    controls.push({
      key : [ 'auto_clean_interval' ],
      convertGet : async (entity, key, meta) => {
        await sensorEndpoint(meta.device).read('sen6xSensor',
                                              [ 'cleanInterval' ]);
      },
      convertSet : async (entity, key, value, meta) => {
        if (!Number.isInteger(value) || value < 0 || value > 254) {
          throw new Error('Cleaning interval must be 0–254 whole days');
        }

        const endpoint = sensorEndpoint(meta.device);
        await endpoint.write('sen6xSensor', {cleanInterval : value});
        await endpoint.read('sen6xSensor', [ 'cleanInterval' ]);
      },
    });

    sensors.push(
        e.enum('manual_clean', access.SET, [ 'START' ])
            .withCategory('config')
            .withDescription(
                'Start a 10-second fan cleaning cycle while the sensor is ready'));
    controls.push({
      key : [ 'manual_clean' ],
      convertSet : async (entity, key, value, meta) => {
        if (value !== 'START' || meta.state.sensor_status !== 'ready') {
          throw new Error('Fan cleaning requires START and a ready sensor');
        }

        await sensorEndpoint(meta.device).write('sen6xSensor',
                                               {manualClean : 1});
      },
    });

    sensors.push(e.enum('reporting_status', access.STATE_GET, reportingStates)
                     .withCategory('diagnostic')
                     .withDescription('Current measurement reporting mode'));
    properties.set('reporting_status', {
      endpoint : 1, cluster : 'sen6xSensor', attribute : 'reportingStatus'
    });
    sensors.push(e.text('sensor_model', access.STATE_GET)
                     .withDescription('Detected sensor model'));
    sensors.push(
        e.enum('sensor_status', access.STATE_GET, sensorStates)
            .withDescription('Sensor connection and acquisition status'));
    properties.set(
        'sensor_model',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'sensorModel'});
    properties.set(
        'sensor_status',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'sensorState'});

    for (const [property, description] of [
             [ 'sensor_serial', 'SEN6x serial number' ],
             [ 'sensor_firmware', 'SEN6x firmware version' ]]) {
      sensors.push(e.text(property, access.STATE_GET)
                       .withCategory('diagnostic')
                       .withDescription(description));
      properties.set(property, {
        endpoint : 1,
        cluster : 'sen6xSensor',
        attribute : 'sensorIdentity'
      });
    }

    sensors.push(
        e.enum('particle_status', access.STATE_GET, particleStates)
            .withCategory('diagnostic')
            .withDescription(
                'Particle band availability and SEN6x fan or PM warnings'));
    properties.set(
        'particle_status',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'particleStatus'});

    sensors.push(
        e.binary('fan_speed_warning', access.STATE_GET, true, false)
            .withCategory('diagnostic')
            .withDescription(
                'Fan speed outside tolerance. Particle readings may be unreliable.'));
    sensors.push(
        e.text('sensor_errors', access.STATE_GET)
            .withCategory('diagnostic')
            .withDescription('Latched SEN6x errors since reset or last clear'));
    for (const property of ['fan_speed_warning', 'sensor_errors']) {
      properties.set(
          property,
          {endpoint : 1, cluster : 'sen6xSensor', attribute : 'deviceStatus'});
    }
  }

  return {
    zigbeeModel : [ `${variant.name}-Router` ],
    model : `${variant.name}-Router`,
    vendor : 'DIY-SEN6',
    description : `${variant.name} air quality sensor and Zigbee router`,
    ota : variant.universal
              ? {manufacturerName : 'DIY-SEN6', modelId : 'SEN6x-Router'}
              : undefined,
    extend : variant.universal
                 ? [ m.deviceAddCustomCluster('sen6xSensor', sensorCluster) ]
                 : [],
    fromZigbee,
    toZigbee : [
      {
        key : [...properties.keys() ],
        convertGet : async (entity, key, meta) => {
          const sensor = properties.get(key);
          if (sensor.cluster === 'sen6xSensor') sensorEndpoint(meta.device);
          await meta.device.getEndpoint(sensor.endpoint).read(sensor.cluster, [
            sensor.attribute
          ]);
        },
      },
      ...controls
    ],
    exposes : variant.universal
                  ? (device) => {
                      const detected = detectedVariant(device);
                      return sensors.filter(expose => {
                        const field = properties.get(expose.property);
                        return !field || available(field, detected);
                      });
                    }
                  : sensors,
    configure : async (device, coordinatorEndpoint) => {
      const endpoint = device.getEndpoint(1);
      let seconds = 30;
      let managed;
      let detected;

      if (variant.universal) {
        device.addCustomCluster('sen6xSensor', sensorCluster);
        await reporting.bind(endpoint, coordinatorEndpoint, [ 'sen6xSensor' ]);

        managed = await readReporting(endpoint);
        const statusReporting = [
          'sensorModel', 'sensorState', 'deviceStatus', 'particleStatus'
        ].map((attribute) => ({
                attribute,
                minimumReportInterval : 0,
                maximumReportInterval : managed ? 3600 : 60,
              }));
        statusReporting.push({
          attribute : 'sensorIdentity',
          minimumReportInterval : 0,
          maximumReportInterval : 3600
        });
        if (managed) {
          try {
            const state = await endpoint.read('sen6xSensor', [ 'reportingStatus' ]);
            if (state?.reportingStatus !== undefined) {
              statusReporting.push({
                attribute : 'reportingStatus',
                minimumReportInterval : 0,
                maximumReportInterval : 3600
              });
            }
          } catch (error) {
            if (error.code !== Zcl.Status.UNSUPPORTED_ATTRIBUTE) {
              throw error;
            }
          }
        }
        await endpoint.configureReporting('sen6xSensor', statusReporting);

        const settings = await endpoint.read('sen6xSensor', [
          'sensorModel', 'sensorState', 'deviceStatus', 'particleStatus',
          'cleanInterval', 'reportInterval'
        ]);
        cacheModel(endpoint, settings?.sensorModel);
        detected = variants[settings?.sensorModel];
        if (validInterval(settings?.reportInterval)) {
          seconds = settings.reportInterval;
        }

        await endpoint.read('sen6xSensor', [ 'sensorIdentity' ]);
      }

      for (const field of fields) {
        if (!available(field, detected)) continue;
        const target = device.getEndpoint(field.endpoint);
        const missingOptionalEndpoint =
            !target && field.requires === 'universal';
        if (missingOptionalEndpoint) {
          continue;
        }

        await reporting.bind(target, coordinatorEndpoint, [ field.cluster ]);
        await configureMeasurement(target, field, seconds, managed);
        await target.read(field.cluster, [ field.attribute ]);
      }

      device.powerSource = 'DC Source';
      await device.save();
    },
  };
}

export default [
  ...variants.map(createDefinition),
  createDefinition({
    name : 'SEN6x',
    gas : true,
    co2 : true,
    formaldehyde : true,
    universal : true
  }),
];
